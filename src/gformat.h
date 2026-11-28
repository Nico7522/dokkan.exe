// printf / scanf engines reading AArch64 variadic arguments.
#pragma once
#include <string>

#include "runtime.h"

struct ArgSrc {
  virtual u64 gp() = 0;
  virtual double fp() = 0;
  virtual ~ArgSrc() = default;
};

// Variadic arguments still in registers / on the stack (AAPCS64, Linux flavour).
struct RegArgs : ArgSrc {
  const rt::Ctx& c;
  int g, f = 0, st = 0;
  RegArgs(const rt::Ctx& ctx, int first_gp, int first_fp = 0) : c(ctx), g(first_gp), f(first_fp) {}
  u64 gp() override { return g < 8 ? c.x(g++) : c.stack(st++); }
  double fp() override {
    if (f < 8) return c.d(f++);
    u64 v = c.stack(st++);
    double d;
    std::memcpy(&d, &v, 8);
    return d;
  }
};

// A guest va_list (struct { __stack, __gr_top, __vr_top, __gr_offs, __vr_offs }).
struct VaArgs : ArgSrc {
  u64 stk, grtop, vrtop;
  i32 groffs, vroffs;
  explicit VaArgs(u64 va)
      : stk(rt::rd<u64>(va)), grtop(rt::rd<u64>(va + 8)), vrtop(rt::rd<u64>(va + 16)),
        groffs(rt::rd<i32>(va + 24)), vroffs(rt::rd<i32>(va + 28)) {}
  u64 gp() override {
    if (groffs < 0) {
      u64 v = rt::rd<u64>(grtop + groffs);
      groffs += 8;
      return v;
    }
    u64 v = rt::rd<u64>(stk);
    stk += 8;
    return v;
  }
  double fp() override {
    if (vroffs < 0) {
      double v = rt::rd<double>(vrtop + vroffs);
      vroffs += 16;
      return v;
    }
    double v = rt::rd<double>(stk);
    stk += 8;
    return v;
  }
};

std::string gformat(const char* fmt, ArgSrc& a);
int gscan(const char* input, const char* fmt, ArgSrc& a);
std::string utf32_to_utf8(const u32* s, i64 max_chars = -1);
void append_utf8(std::string& out, u32 cp);
