#include "runtime.h"

#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

#include "heap.h"

namespace rt {
namespace {

uc_engine* g_uc = nullptr;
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
u64 g_stack_top = 0;
int g_depth = 0;
u64 g_tls = 0;

std::unordered_map<std::string, Handler>& registry() {
  static std::unordered_map<std::string, Handler> m;
  return m;
}

void vlog(const char* fmt, va_list ap) {
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  fflush(stderr);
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
  Ctx c{uc, s.name.c_str(), s.user};
  if (g_trace) log("[call] %s(0x%llx, 0x%llx, 0x%llx) <- %s", c.name, c.x(0), c.x(1), c.x(2), sym(c.lr()).c_str());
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
  log("[CRASH] invalid %s of %d bytes at 0x%llx (value 0x%llx)", kind, size, address, value);
  log("        pc=%s lr=%s sp=0x%llx", sym(pc).c_str(), sym(lr).c_str(), sp);
  for (int i = 0; i < 8; i++) {
    u64 v = 0;
    uc_reg_read(uc, UC_ARM64_REG_X0 + i, &v);
    log("        x%d=0x%llx", i, v);
  }
  return false;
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
  va_list ap;
  va_start(ap, fmt);
  fputs("[FATAL] ", stderr);
  vlog(fmt, ap);
  va_end(ap);
  dump_stats();
  ExitProcess(1);
}

void quit(int code) {
  log("[exit] guest exited with code %d", code);
  dump_stats();
  ExitProcess((UINT)code);
}

bool trace() { return g_trace; }
uc_engine* engine() { return g_uc; }

void init() {
  g_trace = getenv("DOKKAN_TRACE") != nullptr;
  void* mem = VirtualAlloc(reinterpret_cast<void*>(ARENA_BASE), ARENA_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (mem != reinterpret_cast<void*>(ARENA_BASE)) fatal("cannot reserve guest arena at 0x%llx (error %lu)", ARENA_BASE, GetLastError());

  uc_err e = uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &g_uc);
  if (e) fatal("uc_open: %s", uc_strerror(e));
  uc_ctl_set_cpu_model(g_uc, UC_CPU_ARM64_MAX);
  e = uc_mem_map_ptr(g_uc, ARENA_BASE, ARENA_SIZE, UC_PROT_ALL, mem);
  if (e) fatal("uc_mem_map_ptr: %s", uc_strerror(e));

  uc_hook h1, h2;
  uc_hook_add(g_uc, &h1, UC_HOOK_INTR, reinterpret_cast<void*>(hook_intr), nullptr, 1, 0);
  uc_hook_add(g_uc, &h2, UC_HOOK_MEM_INVALID, reinterpret_cast<void*>(hook_mem_invalid), nullptr, 1, 0);

  u64 cpacr = 3ull << 20;  // enable FP/SIMD
  uc_reg_write(g_uc, UC_ARM64_REG_CPACR_EL1, &cpacr);

  g_ret_addr = STUB_BASE + STUB_SIZE - 16;
  wr<u32>(g_ret_addr, 0xD503201F);  // nop: emulation stops when PC reaches it
  wr<u32>(g_ret_addr + 4, 0xD503201F);

  heap::init(HEAP_BASE, HEAP_SIZE);

  g_stack_top = STACK_BASE + 0x800000 - 0x100;  // 8 MB main stack
  u64 sp = g_stack_top;
  uc_reg_write(g_uc, UC_ARM64_REG_SP, &sp);

  // Bionic-style TLS block: slot 0 = self, slot 5 (0x28) = stack guard, errno at +0x800.
  g_tls = data_alloc(0x1000, 64);
  wr<u64>(g_tls, g_tls);
  wr<u64>(g_tls + 0x28, 0x5a5ac0dedeadbeefull);
  uc_reg_write(g_uc, UC_ARM64_REG_TPIDR_EL0, &g_tls);
}

u64 tls() { return g_tls; }
u64 errno_addr() { return tls() + 0x800; }
void set_errno(int e) { wr<i32>(errno_addr(), e); }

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
  uc_ctl_remove_cache(g_uc, a, a + 8);
  return a;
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

u64 call(u64 fn, std::initializer_list<u64> args) {
  if (!fn) fatal("call to null guest function");
  uc_context* saved = nullptr;
  if (g_depth > 0) {
    uc_context_alloc(g_uc, &saved);
    uc_context_save(g_uc, saved);
  } else {
    u64 sp = g_stack_top;
    uc_reg_write(g_uc, UC_ARM64_REG_SP, &sp);
  }
  int i = 0;
  for (u64 a : args) {
    u64 v = a;
    uc_reg_write(g_uc, UC_ARM64_REG_X0 + i++, &v);
  }
  uc_reg_write(g_uc, UC_ARM64_REG_LR, &g_ret_addr);
  g_depth++;
  uc_err e = uc_emu_start(g_uc, fn, g_ret_addr, 0, 0);
  g_depth--;
  u64 pc = 0, r = 0;
  uc_reg_read(g_uc, UC_ARM64_REG_PC, &pc);
  uc_reg_read(g_uc, UC_ARM64_REG_X0, &r);
  if (e) fatal("emulation of %s failed: %s (pc=%s)", sym(fn).c_str(), uc_strerror(e), sym(pc).c_str());
  if (pc != g_ret_addr) fatal("emulation of %s stopped early at %s", sym(fn).c_str(), sym(pc).c_str());
  if (saved) {
    uc_context_restore(g_uc, saved);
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
