// Core emulation runtime: one memory arena shared 1:1 between host and guest
// (a guest pointer is a valid host pointer), Unicorn AArch64 CPU, import stubs.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <initializer_list>
#include <unicorn/unicorn.h>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i8 = int8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

namespace rt {

constexpr u64 ARENA_BASE = 0x700000000000ull;
constexpr u64 ARENA_SIZE = 0x50000000ull;  // 1.25 GB
constexpr u64 IMAGE_BASE = ARENA_BASE;
constexpr u64 IMAGE_MAX = 0x08000000ull;
constexpr u64 STUB_BASE = ARENA_BASE + 0x08000000ull;
constexpr u64 STUB_SIZE = 0x00100000ull;
constexpr u64 DATA_BASE = ARENA_BASE + 0x08100000ull;
constexpr u64 DATA_SIZE = 0x00F00000ull;
constexpr u64 STACK_BASE = ARENA_BASE + 0x09000000ull;
constexpr u64 STACK_AREA = 0x04000000ull;
constexpr u64 HEAP_BASE = ARENA_BASE + 0x0D000000ull;
constexpr u64 HEAP_SIZE = ARENA_SIZE - 0x0D000000ull;
constexpr u64 GHIDRA_BIAS = 0x100000;  // image base used by the Ghidra project

template <class T = void>
inline T* ptr(u64 a) { return reinterpret_cast<T*>(a); }
inline u64 gaddr(const void* p) { return reinterpret_cast<u64>(p); }
template <class T>
inline T rd(u64 a) { T v; std::memcpy(&v, ptr(a), sizeof(T)); return v; }
template <class T>
inline void wr(u64 a, T v) { std::memcpy(ptr(a), &v, sizeof(T)); }

// View of the CPU registers during an import call.
struct Ctx {
  uc_engine* uc;
  const char* name;
  u64 user;
  u64 x(int n) const { u64 v = 0; uc_reg_read(uc, UC_ARM64_REG_X0 + n, &v); return v; }
  i32 i(int n) const { return (i32)x(n); }
  const char* s(int n) const { return ptr<const char>(x(n)); }
  double d(int n) const { double v = 0; uc_reg_read(uc, UC_ARM64_REG_D0 + n, &v); return v; }
  float f(int n) const { float v = 0; uc_reg_read(uc, UC_ARM64_REG_S0 + n, &v); return v; }
  u64 sp() const { u64 v = 0; uc_reg_read(uc, UC_ARM64_REG_SP, &v); return v; }
  u64 lr() const { u64 v = 0; uc_reg_read(uc, UC_ARM64_REG_LR, &v); return v; }
  u64 stack(int n) const { return rd<u64>(sp() + 8ull * n); }
  void ret(u64 v) const { uc_reg_write(uc, UC_ARM64_REG_X0, &v); }
  void reti(i64 v) const { ret((u64)v); }
  void retd(double v) const { uc_reg_write(uc, UC_ARM64_REG_D0, &v); }
  void retf(float v) const { uc_reg_write(uc, UC_ARM64_REG_S0, &v); }
  void setx(int n, u64 v) const { uc_reg_write(uc, UC_ARM64_REG_X0 + n, &v); }
};

using Handler = void (*)(Ctx&);
struct Reg { Reg(const char* name, Handler h); };

#define STUB(n)                                         \
  static void n##_impl(rt::Ctx& c);                     \
  static rt::Reg n##_reg(#n, n##_impl);                 \
  static void n##_impl([[maybe_unused]] rt::Ctx& c)

void init();
uc_engine* engine();
bool has_handler(const std::string& name);
u64 stub_for(const std::string& name);                       // trampoline for an import
u64 stub_with(const std::string& name, Handler h, u64 user);  // trampoline with user data
u64 data_alloc(u64 size, u64 align = 16);                     // permanent zeroed guest memory
u64 data_str(const std::string& s);
u64 call(u64 fn, std::initializer_list<u64> args);            // run a guest function
void set_image(u64 base, u64 size);
std::string sym(u64 addr);
u64 tls();          // current thread TLS block (TPIDR_EL0)
u64 errno_addr();
void set_errno(int e);
void log(const char* fmt, ...);
[[noreturn]] void fatal(const char* fmt, ...);
[[noreturn]] void quit(int code);
void dump_stats();
bool trace();

}  // namespace rt
