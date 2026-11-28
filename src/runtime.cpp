#include "runtime.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "heap.h"
#include "platform.h"

namespace rt {
namespace {

struct Stub {
  std::string name;
  Handler h;
  u64 user;
  u64 calls;
};
std::vector<Stub> g_stubs;
std::unordered_map<std::string, u64> g_stub_idx;
u64 g_data_cur = DATA_BASE;
u64 g_ret_addr = 0;
u64 g_img_base = 0, g_img_size = 0;
bool g_trace = false;
void* g_arena = nullptr;

struct GThread {
  uc_engine* uc = nullptr;
  std::atomic<int> in_hook{0};
  u64 tls = 0, stack_top = 0;
  int depth = 0, tid = 0;
  std::unordered_map<u32, u64> keys;
  bool done = false;
  u64 retval = 0, start = 0, arg = 0;
};
thread_local GThread* t_cur = nullptr;
thread_local const char* t_cur_stub = nullptr;  // last import entered on this thread
thread_local u64 t_cur_lr = 0;
thread_local u64 t_slice_start = 0;
u64 g_slice_ms = 3;

LONG WINAPI host_crash(EXCEPTION_POINTERS* e) {
  char msg[512];
  snprintf(msg, sizeof msg, "[HOST CRASH t%d] exception 0x%08lx at %p (access 0x%llx) while in import %s called from %s",
           t_cur ? t_cur->tid : 0, e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
           e->ExceptionRecord->NumberParameters > 1 ? (unsigned long long)e->ExceptionRecord->ExceptionInformation[1] : 0ull,
           t_cur_stub ? t_cur_stub : "?", sym(t_cur_lr).c_str());
  log("%s", msg);
  if (t_cur && t_cur->uc) backtrace(t_cur->uc);
  MessageBoxA(nullptr, msg, "dokkan_loader - crash (details in dokkan.log)", MB_OK | MB_ICONERROR);
  return EXCEPTION_CONTINUE_SEARCH;
}
std::unordered_map<u64, GThread*> g_threads;  // pthread_t (= tls) -> thread
int g_next_tid = 4242;

// Fair ticket lock: only the holder runs guest code.
std::mutex g_m;
std::condition_variable g_cv;
u64 g_next_ticket = 0, g_serving = 0, g_events = 0;
std::atomic<uc_engine*> g_running{nullptr};

std::unordered_map<std::string, Handler>& registry() {
  static std::unordered_map<std::string, Handler> m;
  return m;
}

std::mutex g_log_mtx;
FILE* g_log_file = nullptr;  // dokkan.log next to the project, survives a closed console
void vlog(const char* fmt, va_list ap) {
  std::lock_guard<std::mutex> l(g_log_mtx);
  char buf[4096];
  vsnprintf(buf, sizeof buf, fmt, ap);
  fputs(buf, stderr);
  fputc('\n', stderr);
  fflush(stderr);
  if (g_log_file) {
    fputs(buf, g_log_file);
    fputc('\n', g_log_file);
    fflush(g_log_file);
  }
}

void hook_intr(uc_engine* uc, u32 intno, void*) {
  u64 pc = 0;
  uc_reg_read(uc, UC_ARM64_REG_PC, &pc);
  if (pc < STUB_BASE || pc >= STUB_BASE + STUB_SIZE) fatal("unexpected CPU exception %u at %s", intno, sym(pc).c_str());
  u64 off = pc - STUB_BASE, idx = off / 8;
  if (off % 8 == 0) {  // PC still on the SVC: step over it so the RET runs next
    u64 n = pc + 4;
    uc_reg_write(uc, UC_ARM64_REG_PC, &n);
  }
  if (idx >= g_stubs.size()) fatal("SVC from unknown stub slot %llu", idx);
  Stub& s = g_stubs[idx];
  u64 calls = ++s.calls;
  Handler h = s.h;
  // Cooperative scheduling: switch threads at import calls once the slice is used up.
  if (GetTickCount64() - t_slice_start >= g_slice_ms) yield();
  platform::pump();  // keep the window responsive during long frames (main thread only)
  Ctx c{uc, s.name.c_str(), s.user};
  t_cur_stub = c.name;
  t_cur_lr = c.lr();
  if (g_trace) log("[call t%d] %s(0x%llx, 0x%llx, 0x%llx) <- %s", tid(), c.name, c.x(0), c.x(1), c.x(2), sym(c.lr()).c_str());
  struct InHook {
    InHook() { if (t_cur) t_cur->in_hook++; }
    ~InHook() { if (t_cur) t_cur->in_hook--; }
  } in_hook_guard;
  if (h) {
    h(c);
  } else {
    if (calls <= 3)
      log("[UNIMPL] %s(0x%llx, 0x%llx, 0x%llx, 0x%llx) <- %s", c.name, c.x(0), c.x(1), c.x(2), c.x(3), sym(c.lr()).c_str());
    c.ret(0);
  }
}

bool hook_mem_invalid(uc_engine* uc, uc_mem_type type, u64 address, int size, i64 value, void*) {
  u64 pc = 0, lr = 0, sp = 0;
  uc_reg_read(uc, UC_ARM64_REG_PC, &pc);
  uc_reg_read(uc, UC_ARM64_REG_LR, &lr);
  uc_reg_read(uc, UC_ARM64_REG_SP, &sp);
  const char* kind = type == UC_MEM_READ_UNMAPPED ? "read" : type == UC_MEM_WRITE_UNMAPPED ? "write"
                   : type == UC_MEM_FETCH_UNMAPPED ? "fetch" : "access";
  log("[CRASH t%d] invalid %s of %d bytes at 0x%llx (value 0x%llx)", tid(), kind, size, address, value);
  log("        pc=%s lr=%s sp=0x%llx", sym(pc).c_str(), sym(lr).c_str(), sp);
  for (int i = 0; i < 8; i++) {
    u64 v = 0;
    uc_reg_read(uc, UC_ARM64_REG_X0 + i, &v);
    log("        x%d=0x%llx", i, v);
  }
  u64 x16 = 0, x17 = 0;
  uc_reg_read(uc, UC_ARM64_REG_X16, &x16);
  uc_reg_read(uc, UC_ARM64_REG_X17, &x17);
  log("        x16=0x%llx x17=0x%llx", x16, x17);
  backtrace(uc);
  return false;
}

uc_engine* make_engine(size_t tcg_mb, u64 tls) {
  uc_engine* uc = nullptr;
  uc_err e = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc);
  if (e) fatal("uc_open: %s", uc_strerror(e));
  uc_ctl_set_cpu_model(uc, UC_CPU_ARM64_MAX);
  uc_ctl_set_tcg_buffer_size(uc, (u32)(tcg_mb << 20));
  e = uc_mem_map_ptr(uc, ARENA_BASE, ARENA_SIZE, UC_PROT_ALL, g_arena);
  if (e) fatal("uc_mem_map_ptr: %s", uc_strerror(e));
  uc_hook h1, h2;
  uc_hook_add(uc, &h1, UC_HOOK_INTR, reinterpret_cast<void*>(hook_intr), nullptr, 1, 0);
  uc_hook_add(uc, &h2, UC_HOOK_MEM_INVALID, reinterpret_cast<void*>(hook_mem_invalid), nullptr, 1, 0);
  u64 cpacr = 3ull << 20;  // enable FP/SIMD
  uc_reg_write(uc, UC_ARM64_REG_CPACR_EL1, &cpacr);
  uc_reg_write(uc, UC_ARM64_REG_TPIDR_EL0, &tls);
  return uc;
}

GThread* new_thread(u64 stack_top) {
  GThread* t = new GThread;
  t->tid = g_next_tid++;
  t->stack_top = stack_top;
  // Bionic-style TLS block: slot 0 = self, slot 5 (0x28) = stack guard, errno at +0x800.
  t->tls = data_alloc(0x1000, 64);
  wr<u64>(t->tls, t->tls);
  wr<u64>(t->tls + 0x28, 0x5a5ac0dedeadbeefull);
  g_threads[t->tls] = t;
  return t;
}

std::atomic<GThread*> g_holder{nullptr};
std::atomic<u64> g_holder_since{0};

// Reports guest threads that keep the lock for a long time without calling any import.
void spin_detector() {
  for (;;) {
    Sleep(500);
    GThread* h = g_holder.load();
    u64 since = g_holder_since.load();
    if (!h || !h->uc || GetTickCount64() - since < 1000) continue;
    u64 pc = 0, lr = 0;
    uc_reg_read(h->uc, UC_ARM64_REG_PC, &pc);
    uc_reg_read(h->uc, UC_ARM64_REG_LR, &lr);
    log("[spin] t%d has run %llu ms without yielding: pc=%s lr=%s", h->tid, GetTickCount64() - since, sym(pc).c_str(), sym(lr).c_str());
  }
}

void watchdog() {
  static const DWORD slice = getenv("DOKKAN_SLICE_MS") ? (DWORD)atoi(getenv("DOKKAN_SLICE_MS")) : 3;
  static const bool force = getenv("DOKKAN_FORCE_PREEMPT") != nullptr;  // test: stop even with no waiters
  for (;;) {
    Sleep(slice);
    bool waiting;
    {
      std::lock_guard<std::mutex> l(g_m);
      waiting = force || g_next_ticket - g_serving > 1;
    }
    uc_engine* r = g_running.load();
    GThread* h = g_holder.load();
    if (waiting && r && h && h->uc == r && h->in_hook == 0) uc_emu_stop(r);
  }
}

}  // namespace

Reg::Reg(const char* name, Handler h) { registry()[name] = h; }

void log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vlog(fmt, ap);
  va_end(ap);
}

void fatal(const char* fmt, ...) {
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  log("[FATAL] %s", msg);
  dump_stats();
  // Visible even when started by double-click (the console closes with the process).
  MessageBoxA(nullptr, msg, "dokkan_loader - fatal error", MB_OK | MB_ICONERROR);
  ExitProcess(1);
}

void quit(int code) {
  log("[exit] guest exited with code %d", code);
  dump_stats();
  ExitProcess((UINT)code);
}

bool trace() { return g_trace; }

void init() {
  g_trace = getenv("DOKKAN_TRACE") != nullptr;
  g_log_file = fopen("dokkan.log", "w");
  SetUnhandledExceptionFilter(host_crash);
  g_arena = VirtualAlloc(reinterpret_cast<void*>(ARENA_BASE), ARENA_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (g_arena != reinterpret_cast<void*>(ARENA_BASE))
    fatal("cannot reserve guest arena at 0x%llx (error %lu)", ARENA_BASE, GetLastError());

  g_ret_addr = STUB_BASE + STUB_SIZE - 16;
  wr<u32>(g_ret_addr, 0xD503201F);  // nop: emulation stops when PC reaches it
  wr<u32>(g_ret_addr + 4, 0xD503201F);
  heap::init(HEAP_BASE, HEAP_SIZE);

  GThread* main = new_thread(STACK_BASE + STACK_AREA - 0x100);
  main->uc = make_engine(1024, main->tls);
  t_cur = main;
  gil_acquire();
  if (getenv("DOKKAN_SLICE_MS")) g_slice_ms = (u64)atoi(getenv("DOKKAN_SLICE_MS"));
  // Scheduling is cooperative (threads switch at import calls and at yield points
  // inserted into busy-wait loops). Asynchronous preemption with uc_emu_stop from
  // another thread corrupts guest state when several engines run, so it is opt-in.
  if (getenv("DOKKAN_ASYNC_PREEMPT")) std::thread(watchdog).detach();
  std::thread(spin_detector).detach();
}

// ---------------- global lock ----------------
void gil_acquire() {
  std::unique_lock<std::mutex> l(g_m);
  u64 t = g_next_ticket++;
  g_cv.wait(l, [&] { return g_serving == t; });
  g_running = t_cur && t_cur->depth == 1 ? t_cur->uc : nullptr;
  t_slice_start = GetTickCount64();
  g_holder = t_cur;
  g_holder_since = t_slice_start;
}

void gil_release() {
  g_running = nullptr;
  {
    std::lock_guard<std::mutex> l(g_m);
    g_serving++;
  }
  g_cv.notify_all();
}

void notify() {
  {
    std::lock_guard<std::mutex> l(g_m);
    g_events++;
  }
  g_cv.notify_all();
}

bool block_until(const std::function<bool()>& pred, i64 timeout_ms) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
  while (!pred()) {
    u64 seen;
    {
      std::lock_guard<std::mutex> l(g_m);
      seen = g_events;
    }
    gil_release();
    {
      std::unique_lock<std::mutex> l(g_m);
      if (timeout_ms < 0) g_cv.wait(l, [&] { return g_events != seen; });
      else g_cv.wait_until(l, deadline, [&] { return g_events != seen; });
    }
    gil_acquire();
    if (timeout_ms >= 0 && std::chrono::steady_clock::now() >= deadline) return pred();
  }
  return true;
}

void yield() {
  bool waiting;
  {
    std::lock_guard<std::mutex> l(g_m);
    waiting = g_next_ticket - g_serving > 1;
  }
  if (!waiting) return;
  gil_release();
  gil_acquire();
}

void sleep_ms(i64 ms) {
  gil_release();
  Sleep((DWORD)std::max<i64>(ms, 0));
  gil_acquire();
}

// ---------------- threads ----------------
u64 tls() { return t_cur->tls; }
u64 errno_addr() { return t_cur->tls + 0x800; }
void set_errno(int e) { wr<i32>(errno_addr(), e); }
int tid() { return t_cur ? t_cur->tid : 0; }

u64 spawn(u64 start, u64 arg, u64 stack_size) {
  stack_size = std::max<u64>(stack_size, 8u << 20);  // no guard pages: be generous
  u64 stack = heap::alloc_aligned(64, stack_size);
  GThread* t = new_thread(stack + stack_size - 0x100);
  t->start = start;
  t->arg = arg;
  std::thread([t] {
    t_cur = t;
    gil_acquire();  // Unicorn engine creation touches shared state: do it under the lock
    t->uc = make_engine(128, t->tls);
    t->retval = call(t->start, {t->arg});
    t->done = true;
    notify();
    gil_release();
  }).detach();
  return t->tls;
}

bool thread_finished(u64 thr, u64* retval) {
  auto it = g_threads.find(thr);
  if (it == g_threads.end()) return true;
  if (it->second->done && retval) *retval = it->second->retval;
  return it->second->done;
}

u64 key_get(u32 key) {
  auto it = t_cur->keys.find(key);
  return it == t_cur->keys.end() ? 0 : it->second;
}
void key_set(u32 key, u64 value) { t_cur->keys[key] = value; }

// ---------------- stubs & memory ----------------
bool has_handler(const std::string& name) { return registry().count(name) != 0; }

u64 stub_with(const std::string& name, Handler h, u64 user) {
  auto it = g_stub_idx.find(name);
  if (it != g_stub_idx.end()) return STUB_BASE + it->second * 8;
  u64 idx = g_stubs.size();
  if ((idx + 1) * 8 >= STUB_SIZE - 16) fatal("too many stubs");
  g_stubs.push_back({name, h, user, 0});
  g_stub_idx[name] = idx;
  u64 a = STUB_BASE + idx * 8;
  wr<u32>(a, 0xD4000001u | (static_cast<u32>(idx & 0xFFFF) << 5));  // svc #idx
  wr<u32>(a + 4, 0xD65F03C0u);                                        // ret
  if (t_cur) uc_ctl_remove_cache(t_cur->uc, a, a + 8);
  return a;
}

void hook_function(u64 addr, const std::string& name, Handler h) {
  // Trampoline: [svc #idx] [original instruction] [b addr+4]. The hook stub's own
  // "ret" slot is overwritten, so execution falls through into the moved instruction.
  u64 stub = stub_with(name, h, 0);
  u64 idx = (stub - STUB_BASE) / 8;
  stub_with(name + "#tramp", nullptr, 0);  // next slot holds the branch back
  u32 orig = rd<u32>(addr);
  u64 s1 = STUB_BASE + idx * 8;
  wr<u32>(s1 + 4, orig);
  i64 back = (i64)(addr + 4) - (i64)(s1 + 8);
  wr<u32>(s1 + 8, 0x14000000u | ((u32)(back >> 2) & 0x03FFFFFF));
  i64 fwd = (i64)s1 - (i64)addr;
  if (fwd >= (1ll << 27) || fwd < -(1ll << 27)) fatal("hook_function: target out of branch range");
  wr<u32>(addr, 0x14000000u | ((u32)(fwd >> 2) & 0x03FFFFFF));
}

u64 stub_for(const std::string& name) {
  auto r = registry().find(name);
  return stub_with(name, r == registry().end() ? nullptr : r->second, 0);
}

u64 data_alloc(u64 size, u64 align) {
  u64 a = (g_data_cur + align - 1) & ~(align - 1);
  if (a + size > DATA_BASE + DATA_SIZE) fatal("static data area exhausted");
  g_data_cur = a + size;
  std::memset(ptr(a), 0, size);
  return a;
}

u64 data_str(const std::string& s) {
  u64 a = data_alloc(s.size() + 1, 1);
  std::memcpy(ptr(a), s.c_str(), s.size() + 1);
  return a;
}

u64 call(u64 fn, std::initializer_list<u64> args, std::initializer_list<float> fargs) {
  if (!fn) fatal("call to null guest function");
  GThread* t = t_cur;
  uc_engine* uc = t->uc;
  uc_context* saved = nullptr;
  if (t->depth > 0) {
    uc_context_alloc(uc, &saved);
    uc_context_save(uc, saved);
  } else {
    u64 sp = t->stack_top;
    uc_reg_write(uc, UC_ARM64_REG_SP, &sp);
  }
  int i = 0;
  for (u64 a : args) {
    u64 v = a;
    uc_reg_write(uc, UC_ARM64_REG_X0 + i++, &v);
  }
  i = 0;
  for (float f : fargs) {
    float v = f;
    uc_reg_write(uc, UC_ARM64_REG_S0 + i++, &v);
  }
  uc_reg_write(uc, UC_ARM64_REG_LR, &g_ret_addr);
  t->depth++;
  u64 pc = fn;
  for (;;) {
    // Only the outermost emulation level may be preempted by the watchdog.
    g_running = t->depth == 1 ? uc : nullptr;
    uc_err e = uc_emu_start(uc, pc, g_ret_addr, 0, 0);
    uc_reg_read(uc, UC_ARM64_REG_PC, &pc);
    if (e) fatal("t%d: emulation of %s failed: %s (pc=%s)", t->tid, sym(fn).c_str(), uc_strerror(e), sym(pc).c_str());
    if (pc == g_ret_addr) break;
    yield();  // stopped by the watchdog: let another guest thread run
  }
  t->depth--;
  g_running = t->depth == 1 ? uc : nullptr;
  u64 r = 0;
  uc_reg_read(uc, UC_ARM64_REG_X0, &r);
  if (saved) {
    uc_context_restore(uc, saved);
    uc_context_free(saved);
  }
  return r;
}

void set_image(u64 base, u64 size) {
  g_img_base = base;
  g_img_size = size;
}

std::string sym(u64 a) {
  char b[128];
  if (a >= g_img_base && a < g_img_base + g_img_size)
    snprintf(b, sizeof b, "lib+0x%llx [ghidra 0x%llx]", a - g_img_base, a - g_img_base + GHIDRA_BIAS);
  else if (a >= STUB_BASE && a < STUB_BASE + STUB_SIZE && (a - STUB_BASE) / 8 < g_stubs.size())
    snprintf(b, sizeof b, "<%s>", g_stubs[(a - STUB_BASE) / 8].name.c_str());
  else
    snprintf(b, sizeof b, "0x%llx", a);
  return b;
}

void backtrace(uc_engine* uc) {
  u64 fp = 0, lr = 0;
  uc_reg_read(uc, UC_ARM64_REG_X29, &fp);
  uc_reg_read(uc, UC_ARM64_REG_LR, &lr);
  log("  backtrace (t%d):", tid());
  log("    #0 %s", sym(lr).c_str());
  for (int i = 1; i < 24 && fp >= ARENA_BASE && fp < ARENA_BASE + ARENA_SIZE - 16 && (fp & 7) == 0; i++) {
    u64 ret = rd<u64>(fp + 8);
    if (!ret) break;
    log("    #%d %s", i, sym(ret).c_str());
    fp = rd<u64>(fp);
  }
}

void dump_stats() {
  std::vector<const Stub*> v;
  for (auto& s : g_stubs)
    if (!s.h && s.calls) v.push_back(&s);
  if (v.empty()) return;
  std::sort(v.begin(), v.end(), [](auto a, auto b) { return a->calls > b->calls; });
  log("---- unimplemented imports that were called ----");
  for (auto s : v) log("  %8llu  %s", s->calls, s->name.c_str());
}

}  // namespace rt
