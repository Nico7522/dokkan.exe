// OpenSL ES (libOpenSLES) on top of Windows waveOut.
// Supports what CRI Atom uses: engine, output mix, PCM buffer-queue audio players.
#include <windows.h>
#include <mmsystem.h>

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "heap.h"
#include "runtime.h"

using rt::rd;
using rt::wr;

namespace {

enum Itf { I_OBJECT, I_ENGINE, I_PLAY, I_BUFFERQUEUE, I_VOLUME, I_ANDROIDCONFIG, I_COUNT };
const int ITF_METHODS[I_COUNT] = {11, 13, 12, 4, 9, 4};
const char* ITF_NAMES[I_COUNT] = {"Object", "Engine", "Play", "BufferQueue", "Volume", "AndroidConfiguration"};
enum { SL_OK = 0, SL_PARAM = 2, SL_UNSUPPORTED = 12 };
enum { SL_PLAYSTATE_STOPPED = 1, SL_PLAYSTATE_PAUSED = 2, SL_PLAYSTATE_PLAYING = 3 };

std::unordered_map<std::string, u64> g_iids;  // "SL_IID_ENGINE" -> id pointer
u64 g_vtables[I_COUNT];

struct Pending {
  u64 buf, size;
};
struct WaveBuf {
  WAVEHDR hdr{};
  std::vector<char> data;
};
struct SlObject {
  int kind = 0;  // 0 engine, 1 output mix, 2 audio player
  u64 obj = 0;
  u64 itf[I_COUNT] = {};
  u32 state = SL_PLAYSTATE_STOPPED;
  u64 cb = 0, cb_ctx = 0;
  std::deque<Pending> queue;   // enqueued by the guest, not yet finished
  std::deque<WaveBuf*> playing;  // submitted to waveOut, in queue order
  HWAVEOUT wo = nullptr;
  u32 bytes_per_sec = 0;
  u64 play_index = 0;
};
std::unordered_map<u64, SlObject*> g_by_itf;  // any interface cell -> object
std::vector<SlObject*> g_players;
bool g_audio_started = false;

SlObject* self(rt::Ctx& c) {
  auto it = g_by_itf.find(c.x(0));
  return it == g_by_itf.end() ? nullptr : it->second;
}

u64 make_itf(SlObject* o, int itf) {
  u64 cell = rt::data_alloc(16);
  wr<u64>(cell, g_vtables[itf]);
  o->itf[itf] = cell;
  g_by_itf[cell] = o;
  return cell;
}

SlObject* make_object(int kind) {
  SlObject* o = new SlObject;
  o->kind = kind;
  o->obj = make_itf(o, I_OBJECT);
  if (kind == 0) make_itf(o, I_ENGINE);
  if (kind == 1) make_itf(o, I_VOLUME);
  if (kind == 2) {
    make_itf(o, I_PLAY);
    make_itf(o, I_BUFFERQUEUE);
    make_itf(o, I_VOLUME);
    make_itf(o, I_ANDROIDCONFIG);
  }
  return o;
}

int iid_kind(u64 id) {
  for (auto& [name, p] : g_iids) {
    if (p != id) continue;
    if (name == "SL_IID_ENGINE") return I_ENGINE;
    if (name == "SL_IID_PLAY") return I_PLAY;
    if (name == "SL_IID_BUFFERQUEUE" || name == "SL_IID_ANDROIDSIMPLEBUFFERQUEUE") return I_BUFFERQUEUE;
    if (name == "SL_IID_VOLUME") return I_VOLUME;
    if (name == "SL_IID_ANDROIDCONFIGURATION") return I_ANDROIDCONFIG;
  }
  return -1;
}

void open_wave(SlObject* o, u64 format) {
  u32 type = rd<u32>(format);
  u32 ch = rd<u32>(format + 4), rate = rd<u32>(format + 8) / 1000, bits = rd<u32>(format + 12);
  bool is_float = type == 4 && rd<u32>(format + 28) == 3;  // SLAndroidDataFormat_PCM_EX, representation float
  WAVEFORMATEX wf{};
  wf.wFormatTag = is_float ? 3 : WAVE_FORMAT_PCM;
  wf.nChannels = (WORD)ch;
  wf.nSamplesPerSec = rate;
  wf.wBitsPerSample = (WORD)bits;
  wf.nBlockAlign = (WORD)(ch * bits / 8);
  wf.nAvgBytesPerSec = rate * wf.nBlockAlign;
  o->bytes_per_sec = wf.nAvgBytesPerSec;
  MMRESULT r = waveOutOpen(&o->wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL);
  if (r != MMSYSERR_NOERROR) {
    o->wo = nullptr;
    rt::log("[audio] waveOutOpen failed (%u): player will be silent", r);
  }
  rt::log("[audio] player: %u ch, %u Hz, %u bit%s", ch, rate, bits, is_float ? " float" : "");
}

// Audio thread: completes buffers in order and calls the guest's buffer-queue callback.
void audio_thread(rt::Ctx&) {
  for (;;) {
    rt::sleep_ms(5);
    for (SlObject* o : g_players) {
      if (o->state != SL_PLAYSTATE_PLAYING) continue;
      // submit everything enqueued but not yet playing
      while (o->playing.size() < o->queue.size()) {
        const Pending& p = o->queue[o->playing.size()];
        WaveBuf* w = new WaveBuf;
        w->data.assign(rt::ptr<char>(p.buf), rt::ptr<char>(p.buf) + p.size);
        w->hdr.lpData = w->data.data();
        w->hdr.dwBufferLength = (DWORD)w->data.size();
        w->hdr.dwUser = GetTickCount64();
        if (o->wo) {
          waveOutPrepareHeader(o->wo, &w->hdr, sizeof w->hdr);
          waveOutWrite(o->wo, &w->hdr, sizeof w->hdr);
        }
        o->playing.push_back(w);
      }
      // retire finished buffers (or, without a device, buffers whose duration elapsed)
      while (!o->playing.empty()) {
        WaveBuf* w = o->playing.front();
        bool done = o->wo ? (w->hdr.dwFlags & WHDR_DONE) != 0
                          : GetTickCount64() - w->hdr.dwUser >= (u64)w->data.size() * 1000 / std::max<u32>(o->bytes_per_sec, 1);
        if (!done) break;
        if (o->wo) waveOutUnprepareHeader(o->wo, &w->hdr, sizeof w->hdr);
        delete w;
        o->playing.pop_front();
        o->queue.pop_front();
        o->play_index++;
        if (o->cb) rt::call(o->cb, {o->itf[I_BUFFERQUEUE], o->cb_ctx});
      }
    }
  }
}

void start_audio_thread() {
  if (g_audio_started) return;
  g_audio_started = true;
  rt::spawn(rt::stub_with("<audio thread>", audio_thread, 0), 0, 1 << 20);
}

void dispatch(rt::Ctx& c) {
  int itf = (int)(c.user >> 8), m = (int)(c.user & 0xFF);
  SlObject* o = self(c);
  if (!o) { c.ret(SL_PARAM); return; }
  switch (itf) {
    case I_OBJECT:
      switch (m) {
        case 0: c.ret(SL_OK); return;                               // Realize
        case 1: c.ret(SL_OK); return;                               // Resume
        case 2: wr<u32>(c.x(1), 2); c.ret(SL_OK); return;           // GetState: REALIZED
        case 3: {                                                   // GetInterface
          int k = iid_kind(c.x(1));
          if (k < 0 || !o->itf[k]) { c.ret(SL_UNSUPPORTED); return; }
          wr<u64>(c.x(2), o->itf[k]);
          c.ret(SL_OK);
          return;
        }
        case 6:  // Destroy
          if (o->wo) { waveOutReset(o->wo); waveOutClose(o->wo); o->wo = nullptr; }
          o->state = SL_PLAYSTATE_STOPPED;
          return;
        default: c.ret(SL_OK); return;
      }
    case I_ENGINE:
      if (m == 2) {  // CreateAudioPlayer(self, SLObjectItf*, SLDataSource*, SLDataSink*, n, ids, req)
        SlObject* p = make_object(2);
        u64 src = c.x(2);
        open_wave(p, rd<u64>(src + 8));
        g_players.push_back(p);
        wr<u64>(c.x(1), p->obj);
        start_audio_thread();
        c.ret(SL_OK);
        return;
      }
      if (m == 7) {  // CreateOutputMix
        wr<u64>(c.x(1), make_object(1)->obj);
        c.ret(SL_OK);
        return;
      }
      if (m == 8) { wr<u32>(c.x(1), 0); c.ret(SL_OK); return; }
      c.ret(SL_UNSUPPORTED);
      return;
    case I_PLAY:
      switch (m) {
        case 0:  // SetPlayState
          o->state = (u32)c.x(1);
          if (o->wo) { if (o->state == SL_PLAYSTATE_PLAYING) waveOutRestart(o->wo); else waveOutPause(o->wo); }
          c.ret(SL_OK);
          return;
        case 1: wr<u32>(c.x(1), o->state); c.ret(SL_OK); return;
        case 2: wr<u32>(c.x(1), 0xFFFFFFFF); c.ret(SL_OK); return;  // GetDuration: unknown
        case 3: wr<u32>(c.x(1), 0); c.ret(SL_OK); return;           // GetPosition
        default: c.ret(SL_OK); return;
      }
    case I_BUFFERQUEUE:
      switch (m) {
        case 0: o->queue.push_back({c.x(1), c.x(2)}); c.ret(SL_OK); return;  // Enqueue
        case 1:                                                              // Clear
          if (o->wo) waveOutReset(o->wo);
          for (WaveBuf* w : o->playing) { if (o->wo) waveOutUnprepareHeader(o->wo, &w->hdr, sizeof w->hdr); delete w; }
          o->playing.clear();
          o->queue.clear();
          c.ret(SL_OK);
          return;
        case 2:  // GetState -> {count, playIndex}
          wr<u32>(c.x(1), (u32)o->queue.size());
          wr<u32>(c.x(1) + 4, (u32)o->play_index);
          c.ret(SL_OK);
          return;
        case 3: o->cb = c.x(1); o->cb_ctx = c.x(2); c.ret(SL_OK); return;  // RegisterCallback
      }
      c.ret(SL_OK);
      return;
    case I_VOLUME:
      if (m == 1) wr<i16>(c.x(1), 0);
      if (m == 2) wr<i16>(c.x(1), 0);
      if (m == 4) wr<u32>(c.x(1), 0);
      c.ret(SL_OK);
      return;
    case I_ANDROIDCONFIG:
      c.ret(SL_OK);
      return;
  }
  c.ret(SL_UNSUPPORTED);
}

void init_vtables() {
  static bool done = false;
  if (done) return;
  done = true;
  for (int i = 0; i < I_COUNT; i++) {
    g_vtables[i] = rt::data_alloc(8ull * ITF_METHODS[i]);
    for (int m = 0; m < ITF_METHODS[i]; m++)
      wr<u64>(g_vtables[i] + 8ull * m,
              rt::stub_with(std::string("SL") + ITF_NAMES[i] + "::" + std::to_string(m), dispatch, ((u64)i << 8) | (u64)m));
  }
}

}  // namespace

namespace sles {
u64 interface_id(const std::string& name) {
  auto it = g_iids.find(name);
  if (it != g_iids.end()) return it->second;
  u64 id = rt::data_alloc(16);
  for (size_t i = 0; i < 16; i++) wr<u8>(id + i, (u8)(name[(i + 7) % name.size()] ^ (i * 37)));
  return g_iids[name] = id;
}
}  // namespace sles

STUB(slCreateEngine) {
  init_vtables();
  SlObject* e = make_object(0);
  wr<u64>(c.x(0), e->obj);
  c.ret(SL_OK);
}
