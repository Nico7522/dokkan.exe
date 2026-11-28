// dokkan_loader: runs the Android build of libcocos2dcpp.so on Windows by
// emulating its AArch64 code and replacing the Android system libraries.
#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

#include "elf_loader.h"
#include "jni.h"
#include "libc.h"
#include "platform.h"
#include "runtime.h"
#include "vfs.h"

namespace gles {
void load();
void screenshot(const char* path, int w, int h);
}

// The default paths are relative to the Code folder. When the .exe is started by
// double-click its working directory is build\Release: walk up from the .exe
// until a folder whose parent holds extrait_depuis_xapk, and work from there.
static void enter_project_dir() {
  namespace fs = std::filesystem;
  wchar_t buf[MAX_PATH];
  GetModuleFileNameW(nullptr, buf, MAX_PATH);
  for (fs::path p = fs::path(buf).parent_path(); !p.empty() && p != p.root_path(); p = p.parent_path()) {
    std::error_code ec;
    if (fs::is_directory(p.parent_path() / "extrait_depuis_xapk", ec)) {
      fs::current_path(p, ec);
      return;
    }
  }
}

static u64 native(const char* name) {
  u64 a = elf::find_export(name);
  if (!a) rt::fatal("native method %s not found", name);
  return a;
}

int main(int argc, char** argv) {
  enter_project_dir();
  std::string so = "../extrait_depuis_xapk/config.arm64_v8a/lib/arm64-v8a/libcocos2dcpp.so";
  std::string assets = "../extrait_depuis_xapk/com.bandainamcogames.dbzdokkanww/assets";
  std::string sandbox = "sandbox";
  std::string files = "files";  // copy of a device's /data/data/<pkg>/files (optional, read-only)
  int win_w = 540, win_h = 960;
  int max_frames = -1;
  std::vector<std::pair<int, std::string>> shots;  // --screenshot <frame> <file.bmp>
  struct Tap { int frame; float x, y; };
  std::vector<Tap> taps;                            // --tap <frame> <x> <y> (window pixels)
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string k = argv[i];
    if (k == "--tap" && i + 3 < argc) {
      taps.push_back({std::stoi(argv[i + 1]), std::stof(argv[i + 2]), std::stof(argv[i + 3])});
      i += 2;
      continue;
    }
    if (k == "--screenshot" && i + 2 < argc) {
      shots.push_back({std::stoi(argv[i + 1]), argv[i + 2]});
      i++;
      continue;
    }
    if (k == "--so") so = argv[i + 1];
    else if (k == "--assets") assets = argv[i + 1];
    else if (k == "--sandbox") sandbox = argv[i + 1];
    else if (k == "--files") files = argv[i + 1];
    else if (k == "--frames") max_frames = std::stoi(argv[i + 1]);
    else if (k == "--height") { win_h = std::stoi(argv[i + 1]); win_w = win_h * 9 / 16; }
  }

  rt::init();
  vfs::init(sandbox, assets, files);
  libc::init();
  jni::init();
  elf::load(so);

  // 0. Patches to the game code (Ghidra addresses). Online-only services are skipped.
  struct Patch { u64 ghidra; u32 insn; const char* why; };
  const Patch patches[] = {
      {0x0344ec04, 0xD65F03C0, "game's Firebase setup (App::Create + analytics) -> ret"},
      {0x046f1fdc, 0xD65F03C0, "firebase::analytics::Initialize -> ret"},
      {0x046f3584, 0xD65F03C0, "firebase LogAssert -> ret (API calls on an uninitialized SDK become no-ops)"},
  };
  const elf::Image& img = elf::image();
  for (const Patch& p : patches) {
    rt::wr<u32>(img.base + p.ghidra - rt::GHIDRA_BIAS, p.insn);
    rt::log("[patch] 0x%llx: %s", p.ghidra, p.why);
  }

  // Busy-wait loops that never call an import: give other threads a turn there.
  for (u64 g : {0x044e9184ull})
    rt::hook_function(img.base + g - rt::GHIDRA_BIAS, "<yield point>", [](rt::Ctx&) { rt::yield(); });

  // 1. What the Android dynamic linker does: constructors, then JNI_OnLoad.
  u64 argvp = rt::data_alloc(16), envp = rt::data_alloc(16);
  if (img.init_fn) rt::call(img.init_fn, {0, argvp, envp});
  for (u64 i = 0; i < img.init_count; i++) {
    u64 fn = rt::rd<u64>(img.init_array + 8 * i);
    if (fn != 0 && fn != ~0ull) rt::call(fn, {0, argvp, envp});
  }
  rt::log("[boot] %llu static constructors done", img.init_count);
  u64 ver = rt::call(native("JNI_OnLoad"), {jni::vm(), 0});
  rt::log("[boot] JNI_OnLoad returned 0x%llx", ver);
  if (getenv("DOKKAN_STOP_AFTER_ONLOAD")) rt::quit(0);

  // 2. What Cocos2dxActivity.onCreate does on the Java side.
  u64 env = jni::env();
  u64 activity = jni::new_object("com/bandainamcogames/dbzdokkanww/DokkanActivity");
  u64 asset_mgr = jni::new_object("android/content/res/AssetManager");
  u64 helper_cls = jni::find_class("org/cocos2dx/lib/Cocos2dxHelper");
  bridge::set_activity(activity, asset_mgr);
  rt::call(native("Java_org_cocos2dx_lib_Cocos2dxHelper_nativeSetContext"), {env, helper_cls, activity, asset_mgr});
  rt::call(native("Java_org_cocos2dx_lib_Cocos2dxHelper_nativeSetAudioDeviceInfo"), {env, helper_cls, 0, 48000, 192});
  rt::log("[boot] context set");

  // 3. GLSurfaceView: surface created -> nativeInit, then nativeRender every frame.
  platform::init(win_w, win_h, "Dokkan (dokkan_loader)");
  gles::load();
  int fw, fh;
  platform::framebuffer_size(fw, fh);
  u64 renderer = jni::new_object("org/cocos2dx/lib/Cocos2dxRenderer");
  rt::call(native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeInit"), {env, renderer, (u64)fw, (u64)fh});
  rt::log("[boot] nativeInit(%d, %d) done, entering render loop", fw, fh);

  u64 render = native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeRender");
  u64 t_begin = native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeTouchesBegin");
  u64 t_move = native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeTouchesMove");
  u64 t_end = native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeTouchesEnd");
  u64 key = native("Java_org_cocos2dx_lib_Cocos2dxRenderer_nativeKeyEvent");

  for (int frame = 0; !platform::should_close() && frame != max_frames; frame++) {
    std::vector<platform::Input> inputs = platform::poll();
    for (const Tap& t : taps) {
      float sx = (float)fw / win_w, sy = (float)fh / win_h;
      if (t.frame == frame) inputs.push_back({platform::Input::DOWN, t.x * sx, t.y * sy});
      if (t.frame + 4 == frame) inputs.push_back({platform::Input::UP, t.x * sx, t.y * sy});
    }
    for (const platform::Input& in : inputs) {
      switch (in.type) {
        case platform::Input::DOWN: rt::call(t_begin, {env, renderer, 0}, {in.x, in.y}); break;
        case platform::Input::UP: rt::call(t_end, {env, renderer, 0}, {in.x, in.y}); break;
        case platform::Input::MOVE: {
          // nativeTouchesMove(int[] ids, float[] xs, float[] ys)
          i32 id = 0;
          u64 ids = jni::new_int_array(&id, 1);
          u64 xs = jni::new_float_array(&in.x, 1);
          u64 ys = jni::new_float_array(&in.y, 1);
          rt::call(t_move, {env, renderer, ids, xs, ys});
          break;
        }
        case platform::Input::BACK_KEY:
          rt::call(key, {env, renderer, 4, 1});  // KEYCODE_BACK pressed
          rt::call(key, {env, renderer, 4, 0});
          break;
      }
    }
    ULONGLONG t0 = GetTickCount64();
    rt::call(render, {env, renderer});
    if (GetTickCount64() - t0 > 1000) rt::log("[frame] frame %d took %llu ms", frame, GetTickCount64() - t0);
    for (auto& [f, path] : shots)
      if (f == frame) gles::screenshot(path.c_str(), fw, fh);
    rt::gil_release();  // let the game's worker threads run during vsync
    platform::swap();
    rt::gil_acquire();
    if (frame == 0) rt::log("[boot] first frame rendered");
  }

  rt::dump_stats();
  platform::shutdown();
  return 0;
}
