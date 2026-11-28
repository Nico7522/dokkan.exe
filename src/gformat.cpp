#include "gformat.h"

#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

void appendf(std::string& out, const char* spec, ...) {
  va_list ap, ap2;
  va_start(ap, spec);
  va_copy(ap2, ap);
  int n = vsnprintf(nullptr, 0, spec, ap);
  va_end(ap);
  if (n > 0) {
    std::vector<char> b((size_t)n + 1);
    vsnprintf(b.data(), b.size(), spec, ap2);
    out.append(b.data(), (size_t)n);
  }
  va_end(ap2);
}

enum Len { L_NONE, L_HH, L_H, L_L, L_LL, L_Z, L_BIG };

Len parse_len(const char*& p) {
  switch (*p) {
    case 'h': p++; if (*p == 'h') { p++; return L_HH; } return L_H;
    case 'l': p++; if (*p == 'l') { p++; return L_LL; } return L_L;
    case 'q': p++; return L_LL;
    case 'z': case 'j': case 't': p++; return L_Z;
    case 'L': p++; return L_BIG;
    default: return L_NONE;
  }
}

}  // namespace

void append_utf8(std::string& o, u32 cp) {
  if (cp < 0x80) o += (char)cp;
  else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
  else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}

std::string utf32_to_utf8(const u32* s, i64 max) {
  std::string o;
  for (i64 i = 0; s[i] && (max < 0 || i < max); i++) append_utf8(o, s[i]);
  return o;
}

std::string gformat(const char* fmt, ArgSrc& a) {
  std::string out;
  if (!fmt) return "(null fmt)";
  for (const char* p = fmt; *p;) {
    if (*p != '%') { out += *p++; continue; }
    const char* start = p++;
    if (*p == '%') { out += '%'; p++; continue; }
    std::string spec = "%";
    while (*p && std::strchr("-+ #0'", *p)) { if (*p != '\'') spec += *p; p++; }
    if (*p == '*') {
      int w = (int)(i32)a.gp();
      if (w < 0) { spec += '-'; w = -w; }
      spec += std::to_string(w);
      p++;
    } else {
      while (isdigit((u8)*p)) spec += *p++;
    }
    int prec = -1;
    if (*p == '.') {
      p++;
      if (*p == '*') { prec = (int)(i32)a.gp(); p++; }
      else { prec = 0; while (isdigit((u8)*p)) prec = prec * 10 + (*p++ - '0'); }
      if (prec >= 0) spec += "." + std::to_string(prec);
    }
    Len len = parse_len(p);
    char conv = *p ? *p++ : 0;
    switch (conv) {
      case 'd': case 'i': {
        i64 v = (i64)a.gp();
        if (len == L_HH) v = (i8)v; else if (len == L_H) v = (i16)v; else if (len == L_NONE) v = (i32)v;
        appendf(out, (spec + "lld").c_str(), (long long)v);
        break;
      }
      case 'u': case 'x': case 'X': case 'o': {
        u64 v = a.gp();
        if (len == L_HH) v = (u8)v; else if (len == L_H) v = (u16)v; else if (len == L_NONE) v = (u32)v;
        appendf(out, (spec + "ll" + conv).c_str(), (unsigned long long)v);
        break;
      }
      case 'c': {
        u32 ch = (u32)a.gp();
        if (len == L_L) { std::string s; append_utf8(s, ch); appendf(out, (spec + "s").c_str(), s.c_str()); }
        else appendf(out, (spec + "c").c_str(), (int)(u8)ch);
        break;
      }
      case 's': {
        u64 sp = a.gp();
        std::string s;
        if (!sp) s = "(null)";
        else if (len == L_L) s = utf32_to_utf8(rt::ptr<u32>(sp), prec);
        else s = prec >= 0 ? std::string(rt::ptr<char>(sp), strnlen(rt::ptr<char>(sp), (size_t)prec)) : std::string(rt::ptr<char>(sp));
        appendf(out, (spec + "s").c_str(), s.c_str());
        break;
      }
      case 'p': appendf(out, "0x%llx", (unsigned long long)a.gp()); break;
      case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
        double v = a.fp();
        appendf(out, (spec + conv).c_str(), v);
        break;
      }
      case 'n': {
        u64 pp = a.gp();
        if (pp) rt::wr<i32>(pp, (i32)out.size());
        break;
      }
      case 'm': out += "(errno)"; break;
      default: out.append(start, p); break;
    }
  }
  return out;
}

int gscan(const char* in, const char* fmt, ArgSrc& a) {
  const char* s = in;
  int assigned = 0;
  bool converted = false;
  for (const char* f = fmt; *f;) {
    if (isspace((u8)*f)) { while (isspace((u8)*s)) s++; f++; continue; }
    if (*f != '%') { if (*s != *f) break; s++; f++; continue; }
    f++;
    if (*f == '%') { while (isspace((u8)*s)) s++; if (*s != '%') break; s++; f++; continue; }
    bool suppress = false;
    if (*f == '*') { suppress = true; f++; }
    int width = 0;
    while (isdigit((u8)*f)) width = width * 10 + (*f++ - '0');
    Len len = parse_len(f);
    char conv = *f ? *f++ : 0;
    if (conv != 'c' && conv != '[' && conv != 'n') while (isspace((u8)*s)) s++;
    if (conv == 'n') { if (!suppress) rt::wr<i32>(a.gp(), (i32)(s - in)); continue; }
    if (!*s) return converted ? assigned : -1;
    char tok[128];
    size_t maxw = width > 0 && width < 127 ? (size_t)width : 127;
    std::strncpy(tok, s, maxw);
    tok[maxw] = 0;
    bool fail = false;
    switch (conv) {
      case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': {
        int base = conv == 'd' || conv == 'u' ? 10 : conv == 'i' ? 0 : conv == 'o' ? 8 : 16;
        char* e;
        u64 v = (conv == 'd' || conv == 'i') ? (u64)strtoll(tok, &e, base) : strtoull(tok, &e, base);
        if (e == tok) { fail = true; break; }
        s += e - tok;
        converted = true;
        if (!suppress) {
          u64 pp = a.gp();
          if (conv == 'p' || len == L_L || len == L_LL || len == L_Z) rt::wr<u64>(pp, v);
          else if (len == L_HH) rt::wr<u8>(pp, (u8)v);
          else if (len == L_H) rt::wr<u16>(pp, (u16)v);
          else rt::wr<u32>(pp, (u32)v);
          assigned++;
        }
        break;
      }
      case 'f': case 'e': case 'g': case 'E': case 'G': case 'a': {
        char* e;
        double v = strtod(tok, &e);
        if (e == tok) { fail = true; break; }
        s += e - tok;
        converted = true;
        if (!suppress) {
          u64 pp = a.gp();
          if (len == L_L) rt::wr<double>(pp, v);
          else if (len == L_BIG) { rt::wr<double>(pp, v); }  // long double: best effort
          else rt::wr<float>(pp, (float)v);
          assigned++;
        }
        break;
      }
      case 's': {
        u64 pp = suppress ? 0 : a.gp();
        int n = 0;
        while (*s && !isspace((u8)*s) && (!width || n < width)) { if (pp) rt::ptr<char>(pp)[n] = *s; n++; s++; }
        if (pp) { rt::ptr<char>(pp)[n] = 0; assigned++; }
        converted = true;
        break;
      }
      case 'c': {
        int w = width ? width : 1;
        u64 pp = suppress ? 0 : a.gp();
        for (int i = 0; i < w && *s; i++, s++) if (pp) rt::ptr<char>(pp)[i] = *s;
        if (pp) assigned++;
        converted = true;
        break;
      }
      case '[': {
        bool neg = false;
        if (*f == '^') { neg = true; f++; }
        bool set[256] = {};
        if (*f == ']') { set[(u8)']'] = true; f++; }
        while (*f && *f != ']') {
          if (f[1] == '-' && f[2] && f[2] != ']') { for (int ch = (u8)f[0]; ch <= (u8)f[2]; ch++) set[ch] = true; f += 3; }
          else set[(u8)*f++] = true;
        }
        if (*f == ']') f++;
        u64 pp = suppress ? 0 : a.gp();
        int n = 0;
        while (*s && (set[(u8)*s] != neg) && (!width || n < width)) { if (pp) rt::ptr<char>(pp)[n] = *s; n++; s++; }
        if (n == 0) { fail = true; break; }
        if (pp) { rt::ptr<char>(pp)[n] = 0; assigned++; }
        converted = true;
        break;
      }
      default: fail = true; break;
    }
    if (fail) break;
  }
  return assigned;
}
