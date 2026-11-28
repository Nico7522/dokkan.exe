// Bionic libc / libm / libdl replacements, executed on the host.
// Guest pointers are host pointers (shared arena), so most string and memory
// functions forward directly to the Windows CRT.
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "elf_loader.h"
#include "gformat.h"
#include "heap.h"
#include "libc.h"
#include "vfs.h"

using rt::ptr;
using rt::rd;
using rt::wr;

namespace {

// ---- Linux errno values used below -------------------------------------
enum { E_PERM = 1, E_NOENT = 2, E_BADF = 9, E_AGAIN = 11, E_NOMEM = 12, E_ACCES = 13, E_EXIST = 17,
       E_NOTDIR = 20, E_ISDIR = 21, E_INVAL = 22, E_NOSYS = 38, E_ILSEQ = 84, E_NETUNREACH = 101,
       E_TIMEDOUT = 110 };

void host_errno() { rt::set_errno(errno); }

// ---- FILE* handling -----------------------------------------------------
constexpr u64 FILE_SIZE = 152;  // sizeof(FILE) in bionic LP64
u64 g_sF = 0;
std::unordered_map<u64, FILE*> g_files;
std::mutex g_files_mtx;

FILE* hf(u64 g) {
  if (g_sF && g >= g_sF && g < g_sF + 3 * FILE_SIZE) {
    u64 i = (g - g_sF) / FILE_SIZE;
    return i == 0 ? stdin : i == 1 ? stdout : stderr;
  }
  std::lock_guard<std::mutex> l(g_files_mtx);
  auto it = g_files.find(g);
  return it == g_files.end() ? nullptr : it->second;
}

u64 wrap_file(FILE* f) {
  if (!f) return 0;
  u64 g = heap::alloc(FILE_SIZE);
  std::memset(ptr(g), 0, FILE_SIZE);
  std::lock_guard<std::mutex> l(g_files_mtx);
  g_files[g] = f;
  return g;
}

std::string fix_mode(const char* m) {
  std::string s = m ? m : "r";
  s.erase(std::remove(s.begin(), s.end(), 'e'), s.end());  // O_CLOEXEC flag
  if (s.find('b') == std::string::npos) s += 'b';
  return s;
}

// ---- misc helpers ---------------------------------------------------------
u64 g_c_locale = 0;
u64 g_locale_name = 0;
std::unordered_map<int, u64> g_strerror;

u64 guest_strdup(const char* s, size_t n) {
  u64 p = heap::alloc(n + 1);
  std::memcpy(ptr(p), s, n);
  ptr<char>(p)[n] = 0;
  return p;
}

int conv_oflags(int f) {
  int r = _O_BINARY;
  int acc = f & 3;
  r |= acc == 0 ? _O_RDONLY : acc == 1 ? _O_WRONLY : _O_RDWR;
  if (f & 0x40) r |= _O_CREAT;
  if (f & 0x80) r |= _O_EXCL;
  if (f & 0x200) r |= _O_TRUNC;
  if (f & 0x400) r |= _O_APPEND;
  return r;
}

void write_stat(u64 g, const struct _stat64& st) {
  std::memset(ptr(g), 0, 128);
  u32 mode = (u32)st.st_mode & 0xF000;
  mode |= (mode == 0x4000) ? 0755 : 0644;
  wr<u64>(g + 0, 0x803);
  wr<u64>(g + 8, (u64)st.st_ino ? (u64)st.st_ino : 1);
  wr<u32>(g + 16, mode);
  wr<u32>(g + 20, 1);
  wr<u32>(g + 24, 10123);
  wr<u32>(g + 28, 10123);
  wr<i64>(g + 48, st.st_size);
  wr<i32>(g + 56, 4096);
  wr<i64>(g + 64, (st.st_size + 511) / 512);
  wr<i64>(g + 72, st.st_atime);
  wr<i64>(g + 88, st.st_mtime);
  wr<i64>(g + 104, st.st_ctime);
}

int do_stat(const char* path, u64 out) {
  std::string hp = vfs::host_path(path);
  struct _stat64 st;
  if (_stat64(hp.c_str(), &st) != 0) { host_errno(); return -1; }
  write_stat(out, st);
  return 0;
}

// guest struct tm (bionic LP64): 9 ints, pad, long gmtoff, const char* zone
void tm_to_host(u64 g, std::tm& t) {
  t.tm_sec = rd<i32>(g); t.tm_min = rd<i32>(g + 4); t.tm_hour = rd<i32>(g + 8);
  t.tm_mday = rd<i32>(g + 12); t.tm_mon = rd<i32>(g + 16); t.tm_year = rd<i32>(g + 20);
  t.tm_wday = rd<i32>(g + 24); t.tm_yday = rd<i32>(g + 28); t.tm_isdst = rd<i32>(g + 32);
}
u64 g_utc_name = 0;
void tm_from_host(u64 g, const std::tm& t, i64 gmtoff = 0) {
  wr<i32>(g, t.tm_sec); wr<i32>(g + 4, t.tm_min); wr<i32>(g + 8, t.tm_hour);
  wr<i32>(g + 12, t.tm_mday); wr<i32>(g + 16, t.tm_mon); wr<i32>(g + 20, t.tm_year);
  wr<i32>(g + 24, t.tm_wday); wr<i32>(g + 28, t.tm_yday); wr<i32>(g + 32, t.tm_isdst);
  wr<i64>(g + 40, gmtoff);
  wr<u64>(g + 48, g_utc_name);
}

void double_to_quad(double d, u8 out[16]) {
  u64 b;
  std::memcpy(&b, &d, 8);
  u64 sign = b >> 63, man = b & ((1ull << 52) - 1);
  i64 exp = (i64)((b >> 52) & 0x7FF);
  u64 hi, lo;
  if (exp == 0 && man == 0) { hi = sign << 63; lo = 0; }
  else if (exp == 0x7FF) { hi = (sign << 63) | (0x7FFFull << 48) | (man >> 4); lo = man << 60; }
  else {
    if (exp == 0) { int sh = 0; while (!(man & (1ull << 52))) { man <<= 1; sh++; } man &= (1ull << 52) - 1; exp = 1 - sh; }
    hi = (sign << 63) | ((u64)(exp - 1023 + 16383) << 48) | (man >> 4);
    lo = man << 60;
  }
  std::memcpy(out, &lo, 8);
  std::memcpy(out + 8, &hi, 8);
}

void ret_quad(rt::Ctx& c, double d) {
  u8 q[16];
  double_to_quad(d, q);
  uc_reg_write(c.uc, UC_ARM64_REG_Q0, q);
}

size_t utf8_decode(const u8* s, size_t n, u32& cp) {
  if (n == 0) return (size_t)-2;
  u8 b = s[0];
  size_t len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
  if (!len) return (size_t)-1;
  if (n < len) return (size_t)-2;
  cp = len == 1 ? b : len == 2 ? (b & 0x1F) : len == 3 ? (b & 0x0F) : (b & 0x07);
  for (size_t i = 1; i < len; i++) {
    if ((s[i] & 0xC0) != 0x80) return (size_t)-1;
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  return len;
}

std::string narrow_ascii(const u32* w, size_t max = 256) {
  std::string s;
  for (size_t i = 0; w[i] && i < max; i++) s += w[i] < 128 ? (char)w[i] : '?';
  return s;
}

bool ctype_ok(i64 v) { return v >= 0 && v <= 255; }

// Process-wide pseudo random generator with bionic's RAND_MAX.
std::mt19937 g_rng(12345);

// pthread keys (single guest thread for now)
std::unordered_map<u32, u64> g_tls_values;
u32 g_next_key = 1;

std::unordered_set<u64> g_mmaps;

}  // namespace

namespace libc {

void init() {
  g_sF = rt::data_alloc(3 * FILE_SIZE);
  g_c_locale = rt::data_alloc(64);
  g_locale_name = rt::data_str("C");
  g_utc_name = rt::data_str("UTC");
  _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {});
}

u64 data_symbol(const std::string& n) {
  if (n == "__sF") return g_sF;
  auto var = [](u64 value) { u64 a = rt::data_alloc(8); wr<u64>(a, value); return a; };
  if (n == "stdin") return var(g_sF);
  if (n == "stdout") return var(g_sF + FILE_SIZE);
  if (n == "stderr") return var(g_sF + 2 * FILE_SIZE);
  if (n == "__stack_chk_guard") return var(rd<u64>(rt::tls() + 0x28));
  if (n == "timezone") return var(0);
  if (n.rfind("SL_IID_", 0) == 0) {  // const SLInterfaceID: pointer to a 16-byte id
    u64 id = rt::data_alloc(16);
    for (size_t i = 0; i < 16; i++) wr<u8>(id + i, (u8)(n[(i + 7) % n.size()] ^ (i * 37)));
    return var(id);
  }
  return 0;
}

}  // namespace libc

// ======================= memory =======================
STUB(malloc) { c.ret(heap::alloc(c.x(0))); }
STUB(free) { heap::release(c.x(0)); }
STUB(calloc) {
  u64 n = c.x(0) * c.x(1);
  u64 p = heap::alloc(n);
  std::memset(ptr(p), 0, n);
  c.ret(p);
}
STUB(realloc) { c.ret(heap::resize(c.x(0), c.x(1))); }
STUB(posix_memalign) {
  wr<u64>(c.x(0), heap::alloc_aligned(c.x(1), c.x(2)));
  c.ret(0);
}
STUB(mmap) {
  u64 len = (c.x(1) + 0xFFF) & ~0xFFFull;
  int flags = c.i(3), fd = c.i(4);
  u64 off = c.x(5);
  u64 p = heap::alloc_aligned(4096, len);
  std::memset(ptr(p), 0, len);
  if (!(flags & 0x20) && fd >= 0) {  // file mapping: copy contents
    i64 old = _lseeki64(fd, 0, SEEK_CUR);
    _lseeki64(fd, (i64)off, SEEK_SET);
    _read(fd, ptr(p), (unsigned)c.x(1));
    _lseeki64(fd, old, SEEK_SET);
  }
  g_mmaps.insert(p);
  c.ret(p);
}
STUB(munmap) {
  if (g_mmaps.erase(c.x(0))) heap::release(c.x(0));
  c.ret(0);
}
STUB(mremap) {
  u64 old = c.x(0), oldsz = c.x(1), newsz = c.x(2);
  u64 p = heap::alloc_aligned(4096, newsz);
  std::memcpy(ptr(p), ptr(old), std::min(oldsz, newsz));
  if (g_mmaps.erase(old)) heap::release(old);
  g_mmaps.insert(p);
  c.ret(p);
}
STUB(mprotect) { c.ret(0); }
STUB(mlock) { c.ret(0); }
STUB(munlock) { c.ret(0); }

STUB(memcpy) { std::memcpy(ptr(c.x(0)), ptr(c.x(1)), c.x(2)); c.ret(c.x(0)); }
STUB(__memcpy_chk) { std::memcpy(ptr(c.x(0)), ptr(c.x(1)), c.x(2)); c.ret(c.x(0)); }
STUB(memmove) { std::memmove(ptr(c.x(0)), ptr(c.x(1)), c.x(2)); c.ret(c.x(0)); }
STUB(memset) { std::memset(ptr(c.x(0)), c.i(1), c.x(2)); c.ret(c.x(0)); }
STUB(__memset_chk) { std::memset(ptr(c.x(0)), c.i(1), c.x(2)); c.ret(c.x(0)); }
STUB(memcmp) { c.reti(std::memcmp(ptr(c.x(0)), ptr(c.x(1)), c.x(2))); }
STUB(memchr) { c.ret(rt::gaddr(std::memchr(ptr(c.x(0)), c.i(1), c.x(2)))); }
STUB(memrchr) {
  const u8* p = ptr<u8>(c.x(0));
  u8 ch = (u8)c.x(1);
  for (u64 n = c.x(2); n-- > 0;)
    if (p[n] == ch) { c.ret(c.x(0) + n); return; }
  c.ret(0);
}

// ======================= strings =======================
STUB(strlen) { c.ret(std::strlen(c.s(0))); }
STUB(__strlen_chk) { c.ret(std::strlen(c.s(0))); }
STUB(strcmp) { c.reti(std::strcmp(c.s(0), c.s(1))); }
STUB(strncmp) { c.reti(std::strncmp(c.s(0), c.s(1), c.x(2))); }
STUB(strcasecmp) { c.reti(_stricmp(c.s(0), c.s(1))); }
STUB(strncasecmp) { c.reti(_strnicmp(c.s(0), c.s(1), c.x(2))); }
STUB(strcpy) { std::strcpy(ptr<char>(c.x(0)), c.s(1)); c.ret(c.x(0)); }
STUB(__strcpy_chk) { std::strcpy(ptr<char>(c.x(0)), c.s(1)); c.ret(c.x(0)); }
STUB(strncpy) { std::strncpy(ptr<char>(c.x(0)), c.s(1), c.x(2)); c.ret(c.x(0)); }
STUB(strcat) { std::strcat(ptr<char>(c.x(0)), c.s(1)); c.ret(c.x(0)); }
STUB(__strcat_chk) { std::strcat(ptr<char>(c.x(0)), c.s(1)); c.ret(c.x(0)); }
STUB(strncat) { std::strncat(ptr<char>(c.x(0)), c.s(1), c.x(2)); c.ret(c.x(0)); }
STUB(__strncat_chk) { std::strncat(ptr<char>(c.x(0)), c.s(1), c.x(2)); c.ret(c.x(0)); }
STUB(strchr) { c.ret(rt::gaddr(std::strchr(c.s(0), c.i(1)))); }
STUB(__strchr_chk) { c.ret(rt::gaddr(std::strchr(c.s(0), c.i(1)))); }
STUB(strrchr) { c.ret(rt::gaddr(std::strrchr(c.s(0), c.i(1)))); }
STUB(__strrchr_chk) { c.ret(rt::gaddr(std::strrchr(c.s(0), c.i(1)))); }
STUB(strstr) { c.ret(rt::gaddr(std::strstr(c.s(0), c.s(1)))); }
STUB(strcasestr) {
  const char* h = c.s(0);
  size_t n = std::strlen(c.s(1));
  for (; *h; h++)
    if (_strnicmp(h, c.s(1), n) == 0) { c.ret(rt::gaddr(h)); return; }
  c.ret(n == 0 ? c.x(0) : 0);
}
STUB(strspn) { c.ret(std::strspn(c.s(0), c.s(1))); }
STUB(strcspn) { c.ret(std::strcspn(c.s(0), c.s(1))); }
STUB(strpbrk) { c.ret(rt::gaddr(std::strpbrk(c.s(0), c.s(1)))); }
STUB(strdup) { c.ret(guest_strdup(c.s(0), std::strlen(c.s(0)))); }
STUB(strtok) { c.ret(rt::gaddr(std::strtok(ptr<char>(c.x(0)), c.s(1)))); }
STUB(strtok_r) { c.ret(rt::gaddr(strtok_s(ptr<char>(c.x(0)), c.s(1), ptr<char*>(c.x(2))))); }
STUB(strerror) {
  int e = c.i(0);
  auto it = g_strerror.find(e);
  if (it == g_strerror.end()) it = g_strerror.emplace(e, rt::data_str(std::strerror(e))).first;
  c.ret(it->second);
}
STUB(strerror_r) {
  strncpy_s(ptr<char>(c.x(1)), c.x(2), std::strerror(c.i(0)), _TRUNCATE);
  c.ret(0);
}
STUB(__gnu_strerror_r) {
  strncpy_s(ptr<char>(c.x(1)), c.x(2), std::strerror(c.i(0)), _TRUNCATE);
  c.ret(c.x(1));
}
STUB(basename) {
  const char* p = std::strrchr(c.s(0), '/');
  c.ret(p ? rt::gaddr(p + 1) : c.x(0));
}

// ======================= number parsing =======================
STUB(atoi) { c.reti(std::atoi(c.s(0))); }
STUB(atol) { c.reti(std::atoll(c.s(0))); }
STUB(atof) { c.retd(std::atof(c.s(0))); }
STUB(strtol) { c.reti(std::strtoll(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtoll) { c.reti(std::strtoll(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtoll_l) { c.reti(std::strtoll(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtoul) { c.ret(std::strtoull(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtoull) { c.ret(std::strtoull(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtoull_l) { c.ret(std::strtoull(c.s(0), ptr<char*>(c.x(1)), c.i(2))); }
STUB(strtod) { c.retd(std::strtod(c.s(0), ptr<char*>(c.x(1)))); }
STUB(strtof) { c.retf(std::strtof(c.s(0), ptr<char*>(c.x(1)))); }
STUB(strtold_l) { ret_quad(c, std::strtod(c.s(0), ptr<char*>(c.x(1)))); }

// ======================= ctype / wide =======================
#define CTYPE(n) STUB(n) { i64 v = (i32)c.x(0); c.reti(ctype_ok(v) ? (::n((int)v) != 0) : 0); }
CTYPE(isalnum) CTYPE(isalpha) CTYPE(isgraph) CTYPE(islower) CTYPE(isprint) CTYPE(isspace) CTYPE(isupper) CTYPE(isxdigit)
STUB(tolower) { i64 v = (i32)c.x(0); c.reti(ctype_ok(v) ? ::tolower((int)v) : v); }
STUB(toupper) { i64 v = (i32)c.x(0); c.reti(ctype_ok(v) ? ::toupper((int)v) : v); }
#define WCTYPE(n) STUB(n) { u32 v = (u32)c.x(0); c.reti(v < 0x10000 ? (::n((wint_t)v) != 0) : 0); }
WCTYPE(iswalnum) WCTYPE(iswalpha) WCTYPE(iswdigit) WCTYPE(iswxdigit)
STUB(iswlower_l) { u32 v = (u32)c.x(0); c.reti(v < 0x10000 ? (::iswlower((wint_t)v) != 0) : 0); }

STUB(wcslen) { u64 n = 0; while (rd<u32>(c.x(0) + 4 * n)) n++; c.ret(n); }
STUB(wmemchr) {
  for (u64 i = 0; i < c.x(2); i++)
    if (rd<u32>(c.x(0) + 4 * i) == (u32)c.x(1)) { c.ret(c.x(0) + 4 * i); return; }
  c.ret(0);
}
STUB(wmemcmp) {
  for (u64 i = 0; i < c.x(2); i++) {
    u32 a = rd<u32>(c.x(0) + 4 * i), b = rd<u32>(c.x(1) + 4 * i);
    if (a != b) { c.reti(a < b ? -1 : 1); return; }
  }
  c.ret(0);
}
STUB(wcrtomb) {
  std::string s;
  append_utf8(s, (u32)c.x(1));
  if (c.x(0)) std::memcpy(ptr(c.x(0)), s.data(), s.size());
  c.ret(c.x(0) ? s.size() : 1);
}
STUB(mbrtowc) {
  if (!c.x(1)) { c.ret(0); return; }
  u32 cp = 0;
  size_t r = utf8_decode(ptr<u8>(c.x(1)), c.x(2), cp);
  if (r == (size_t)-1) rt::set_errno(E_ILSEQ);
  if (r < 5 && c.x(0)) wr<u32>(c.x(0), cp);
  c.ret(r < 5 && cp == 0 ? 0 : r);
}
STUB(mbtowc) {
  if (!c.x(1)) { c.ret(0); return; }
  u32 cp = 0;
  size_t r = utf8_decode(ptr<u8>(c.x(1)), c.x(2), cp);
  if (r >= 5) { c.reti(-1); return; }
  if (c.x(0)) wr<u32>(c.x(0), cp);
  c.reti(cp == 0 ? 0 : (i64)r);
}
STUB(mbrlen) {
  u32 cp = 0;
  size_t r = utf8_decode(ptr<u8>(c.x(0)), c.x(1), cp);
  c.ret(r < 5 && cp == 0 ? 0 : r);
}
static u64 mbs_to_wcs(u64 dst, u64 srcpp, u64 nms, u64 len) {
  const u8* s = ptr<u8>(rd<u64>(srcpp));
  u64 n = 0, used = 0;
  while (n < len || !dst) {
    u32 cp;
    size_t r = utf8_decode(s + used, nms - used, cp);
    if (r == (size_t)-1) { rt::set_errno(E_ILSEQ); return (u64)-1; }
    if (r == (size_t)-2) break;
    if (cp == 0) { if (dst) { wr<u32>(dst + 4 * n, 0); wr<u64>(srcpp, 0); } return n; }
    if (dst) wr<u32>(dst + 4 * n, cp);
    used += r;
    n++;
  }
  if (dst) wr<u64>(srcpp, rt::gaddr(s + used));
  return n;
}
STUB(mbsrtowcs) { c.ret(mbs_to_wcs(c.x(0), c.x(1), (u64)-1 >> 1, c.x(2))); }
STUB(mbsnrtowcs) { c.ret(mbs_to_wcs(c.x(0), c.x(1), c.x(2), c.x(3))); }
STUB(wcsnrtombs) {
  u64 dst = c.x(0), srcpp = c.x(1), nwc = c.x(2), len = c.x(3);
  u64 src = rd<u64>(srcpp), out = 0;
  for (u64 i = 0; i < nwc; i++) {
    u32 cp = rd<u32>(src + 4 * i);
    std::string s;
    if (cp == 0) { if (dst) { wr<u8>(dst + out, 0); wr<u64>(srcpp, 0); } c.ret(out); return; }
    append_utf8(s, cp);
    if (dst && out + s.size() > len) { wr<u64>(srcpp, src + 4 * i); c.ret(out); return; }
    if (dst) std::memcpy(ptr(dst + out), s.data(), s.size());
    out += s.size();
  }
  if (dst) wr<u64>(srcpp, src + 4 * nwc);
  c.ret(out);
}
#define WCSTO(n, conv, retfn)                                    \
  STUB(n) {                                                      \
    std::string s = narrow_ascii(ptr<u32>(c.x(0)));              \
    char* e = nullptr;                                           \
    auto v = conv;                                               \
    if (c.x(1)) wr<u64>(c.x(1), c.x(0) + 4 * (u64)(e - s.c_str())); \
    retfn;                                                       \
  }
WCSTO(wcstol, std::strtoll(s.c_str(), &e, c.i(2)), c.reti(v))
WCSTO(wcstoll, std::strtoll(s.c_str(), &e, c.i(2)), c.reti(v))
WCSTO(wcstoull, std::strtoull(s.c_str(), &e, c.i(2)), c.ret(v))
WCSTO(wcstof, std::strtof(s.c_str(), &e), c.retf(v))
STUB(fputwc) { c.ret(c.x(0)); }
STUB(getwc) { c.ret(0xFFFFFFFF); }
STUB(ungetwc) { c.ret(0xFFFFFFFF); }

// ======================= locale =======================
STUB(setlocale) { c.ret(g_locale_name); }
STUB(newlocale) { c.ret(g_c_locale); }
STUB(freelocale) {}
STUB(uselocale) { c.ret(g_c_locale); }

// ======================= math =======================
#define MATH_D1(n) STUB(n) { c.retd(::n(c.d(0))); }
#define MATH_F1(n) STUB(n) { c.retf(::n(c.f(0))); }
MATH_D1(acos) MATH_D1(asin) MATH_D1(atan) MATH_D1(ceil) MATH_D1(cos) MATH_D1(cosh) MATH_D1(exp)
MATH_D1(floor) MATH_D1(log) MATH_D1(log10) MATH_D1(log2) MATH_D1(sin) MATH_D1(sinh) MATH_D1(sqrt)
MATH_D1(tan) MATH_D1(tanh) MATH_D1(trunc)
MATH_F1(acosf) MATH_F1(asinf) MATH_F1(cosf) MATH_F1(exp2f) MATH_F1(expf) MATH_F1(logf) MATH_F1(log10f)
MATH_F1(sinf) MATH_F1(tanf)
STUB(atan2) { c.retd(::atan2(c.d(0), c.d(1))); }
STUB(atan2f) { c.retf(::atan2f(c.f(0), c.f(1))); }
STUB(pow) { c.retd(::pow(c.d(0), c.d(1))); }
STUB(powf) { c.retf(::powf(c.f(0), c.f(1))); }
STUB(fmod) { c.retd(::fmod(c.d(0), c.d(1))); }
STUB(fmodf) { c.retf(::fmodf(c.f(0), c.f(1))); }
STUB(ldexp) { c.retd(::ldexp(c.d(0), c.i(0))); }
STUB(ldexpf) { c.retf(::ldexpf(c.f(0), c.i(0))); }
STUB(frexp) { int e; c.retd(::frexp(c.d(0), &e)); wr<i32>(c.x(0), e); }
STUB(modf) { double ip; c.retd(::modf(c.d(0), &ip)); wr<double>(c.x(0), ip); }
STUB(nan) { c.retd(std::nan("")); }
STUB(sincosf) {
  float v = c.f(0);
  wr<float>(c.x(0), ::sinf(v));
  wr<float>(c.x(1), ::cosf(v));
}
STUB(div) {
  i32 a = c.i(0), b = c.i(1);
  c.ret((u64)(u32)(a / b) | ((u64)(u32)(a % b) << 32));
}
STUB(rand) { c.reti((i64)(g_rng() & 0x7FFFFFFF)); }
STUB(srand) { g_rng.seed((u32)c.x(0)); }

// ======================= stdio =======================
STUB(printf) { RegArgs a(c, 1); std::string s = gformat(c.s(0), a); fwrite(s.data(), 1, s.size(), stdout); c.ret(s.size()); }
STUB(puts) { fputs(c.s(0), stdout); fputc('\n', stdout); c.ret(1); }
STUB(putchar) { fputc(c.i(0), stdout); c.ret(c.x(0)); }
static void put_bounded(rt::Ctx& c, u64 buf, u64 n, const std::string& s) {
  if (n > 0) {
    u64 k = std::min<u64>(n - 1, s.size());
    std::memcpy(ptr(buf), s.data(), k);
    ptr<char>(buf)[k] = 0;
  }
  c.ret(s.size());
}
STUB(sprintf) { RegArgs a(c, 2); std::string s = gformat(c.s(1), a); std::memcpy(ptr(c.x(0)), s.c_str(), s.size() + 1); c.ret(s.size()); }
STUB(snprintf) { RegArgs a(c, 3); put_bounded(c, c.x(0), c.x(1), gformat(c.s(2), a)); }
STUB(vsnprintf) { VaArgs a(c.x(3)); put_bounded(c, c.x(0), c.x(1), gformat(c.s(2), a)); }
STUB(__vsnprintf_chk) { VaArgs a(c.x(5)); put_bounded(c, c.x(0), c.x(1), gformat(c.s(4), a)); }
STUB(__vsprintf_chk) { VaArgs a(c.x(4)); std::string s = gformat(c.s(3), a); std::memcpy(ptr(c.x(0)), s.c_str(), s.size() + 1); c.ret(s.size()); }
STUB(vasprintf) {
  VaArgs a(c.x(2));
  std::string s = gformat(c.s(1), a);
  wr<u64>(c.x(0), guest_strdup(s.data(), s.size()));
  c.ret(s.size());
}
STUB(fprintf) {
  RegArgs a(c, 2);
  std::string s = gformat(c.s(1), a);
  FILE* f = hf(c.x(0));
  if (f) fwrite(s.data(), 1, s.size(), f);
  c.ret(s.size());
}
STUB(vfprintf) {
  VaArgs a(c.x(2));
  std::string s = gformat(c.s(1), a);
  FILE* f = hf(c.x(0));
  if (f) fwrite(s.data(), 1, s.size(), f);
  c.ret(s.size());
}
STUB(sscanf) { RegArgs a(c, 2); c.reti(gscan(c.s(0), c.s(1), a)); }
STUB(vsscanf) { VaArgs a(c.x(2)); c.reti(gscan(c.s(0), c.s(1), a)); }

STUB(fopen) {
  std::string hp = vfs::host_path(c.s(0));
  FILE* f = fopen(hp.c_str(), fix_mode(c.s(1)).c_str());
  if (!f) host_errno();
  if (rt::trace() || !f) rt::log("[fs] fopen(%s, %s) -> %s", c.s(0), c.s(1), f ? "ok" : "FAIL");
  c.ret(wrap_file(f));
}
STUB(fdopen) { c.ret(wrap_file(_fdopen(c.i(0), fix_mode(c.s(1)).c_str()))); }
STUB(tmpfile) { c.ret(wrap_file(tmpfile())); }
STUB(fclose) {
  FILE* f = hf(c.x(0));
  if (!f) { c.reti(-1); return; }
  int r = f == stdin || f == stdout || f == stderr ? 0 : fclose(f);
  {
    std::lock_guard<std::mutex> l(g_files_mtx);
    if (g_files.erase(c.x(0))) heap::release(c.x(0));
  }
  c.reti(r);
}
#define FILE_OP(n, expr, fail)                    \
  STUB(n) {                                       \
    FILE* f = hf(c.x(0));                         \
    if (!f) { c.reti(fail); return; }             \
    expr;                                         \
  }
FILE_OP(fflush, c.reti(fflush(f)), 0)
FILE_OP(fseek, c.reti(_fseeki64(f, (i64)c.x(1), c.i(2))), -1)
FILE_OP(fseeko, c.reti(_fseeki64(f, (i64)c.x(1), c.i(2))), -1)
FILE_OP(ftell, c.reti(_ftelli64(f)), -1)
FILE_OP(ftello, c.reti(_ftelli64(f)), -1)
FILE_OP(feof, c.reti(feof(f)), 1)
FILE_OP(ferror, c.reti(ferror(f)), 1)
FILE_OP(clearerr, clearerr(f), 0)
FILE_OP(fileno, c.reti(_fileno(f)), -1)
FILE_OP(getc, c.reti(getc(f)), -1)
FILE_OP(setbuf, (void)0, 0)
FILE_OP(setvbuf, c.ret(0), 0)
STUB(fread) {
  FILE* f = hf(c.x(3));
  c.ret(f ? fread(ptr(c.x(0)), c.x(1), c.x(2), f) : 0);
}
STUB(fwrite) {
  FILE* f = hf(c.x(3));
  c.ret(f ? fwrite(ptr(c.x(0)), c.x(1), c.x(2), f) : 0);
}
STUB(fputs) { FILE* f = hf(c.x(1)); c.reti(f ? fputs(c.s(0), f) : -1); }
STUB(fputc) { FILE* f = hf(c.x(1)); c.reti(f ? fputc(c.i(0), f) : -1); }
STUB(ungetc) { FILE* f = hf(c.x(1)); c.reti(f ? ungetc(c.i(0), f) : -1); }
STUB(fgets) {
  FILE* f = hf(c.x(2));
  c.ret(f && fgets(ptr<char>(c.x(0)), c.i(1), f) ? c.x(0) : 0);
}
STUB(popen) { c.ret(0); }
STUB(pclose) { c.reti(-1); }

// ======================= file descriptors =======================
static int do_open(const char* path, int flags, int mode) {
  std::string hp = vfs::host_path(path);
  if (flags & 0x4000) {  // O_DIRECTORY
    if (std::filesystem::is_directory(hp)) return _open("NUL", _O_RDONLY);
    rt::set_errno(E_NOTDIR);
    return -1;
  }
  int fd = _open(hp.c_str(), conv_oflags(flags), _S_IREAD | _S_IWRITE);
  (void)mode;
  if (fd < 0) host_errno();
  if (rt::trace() || fd < 0) rt::log("[fs] open(%s, 0x%x) -> %d", path, flags, fd);
  return fd;
}
STUB(open) { c.reti(do_open(c.s(0), c.i(1), c.i(2))); }
STUB(__open_2) { c.reti(do_open(c.s(0), c.i(1), 0)); }
STUB(close) { c.reti(c.i(0) > 2 ? _close(c.i(0)) : 0); }
STUB(read) { int r = _read(c.i(0), ptr(c.x(1)), (unsigned)c.x(2)); if (r < 0) host_errno(); c.reti(r); }
STUB(write) { int r = _write(c.i(0), ptr(c.x(1)), (unsigned)c.x(2)); if (r < 0) host_errno(); c.reti(r); }
STUB(__write_chk) { c.reti(_write(c.i(0), ptr(c.x(1)), (unsigned)c.x(2))); }
STUB(lseek) { c.reti(_lseeki64(c.i(0), (i64)c.x(1), c.i(2))); }
STUB(lseek64) { c.reti(_lseeki64(c.i(0), (i64)c.x(1), c.i(2))); }
STUB(fstat) {
  struct _stat64 st;
  if (_fstat64(c.i(0), &st) != 0) { host_errno(); c.reti(-1); return; }
  write_stat(c.x(1), st);
  c.ret(0);
}
STUB(stat) { c.reti(do_stat(c.s(0), c.x(1))); }
STUB(lstat) { c.reti(do_stat(c.s(0), c.x(1))); }
STUB(access) {
  int r = _access(vfs::host_path(c.s(0)).c_str(), c.i(1) & 6);
  if (r) host_errno();
  if (rt::trace()) rt::log("[fs] access(%s) -> %d", c.s(0), r);
  c.reti(r);
}
STUB(mkdir) {
  int r = _mkdir(vfs::host_path(c.s(0)).c_str());
  if (r) host_errno();
  c.reti(r);
}
STUB(rmdir) { c.reti(_rmdir(vfs::host_path(c.s(0)).c_str())); }
STUB(unlink) { int r = _unlink(vfs::host_path(c.s(0)).c_str()); if (r) host_errno(); c.reti(r); }
STUB(remove) { int r = ::remove(vfs::host_path(c.s(0)).c_str()); if (r) host_errno(); c.reti(r); }
STUB(rename) {
  std::string a = vfs::host_path(c.s(0)), b = vfs::host_path(c.s(1));
  MoveFileExA(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING);
  c.ret(0);
}
STUB(getcwd) {
  const char* cwd = "/";
  if (c.x(1) < 2) { rt::set_errno(E_INVAL); c.ret(0); return; }
  std::strcpy(ptr<char>(c.x(0)), cwd);
  c.ret(c.x(0));
}
STUB(readlink) { rt::set_errno(E_INVAL); c.reti(-1); }
STUB(fsync) { c.ret(0); }
STUB(ftruncate) { c.reti(_chsize_s(c.i(0), (i64)c.x(1)) ? -1 : 0); }
STUB(fchmod) { c.ret(0); }
STUB(fchown) { c.ret(0); }
STUB(flock) { c.ret(0); }
STUB(fcntl) { c.ret(0); }
STUB(ioctl) { rt::set_errno(E_INVAL); c.reti(-1); }
STUB(utimes) { c.ret(0); }
STUB(dup2) { c.reti(_dup2(c.i(0), c.i(1)) == 0 ? c.i(1) : -1); }
STUB(umask) { c.ret(022); }
STUB(__umask_chk) { c.ret(022); }
STUB(mkstemp) {
  char* t = ptr<char>(c.x(0));
  size_t n = std::strlen(t);
  for (size_t i = n >= 6 ? n - 6 : 0; i < n; i++) t[i] = "abcdefghijklmnopqrstuvwxyz"[g_rng() % 26];
  c.reti(do_open(t, 0x42 | 0x80, 0600));
}
STUB(__FD_CLR_chk) {
  int fd = c.i(0);
  u64 w = c.x(1) + 8ull * (fd / 64);
  wr<u64>(w, rd<u64>(w) & ~(1ull << (fd % 64)));
}

// ---- directories ----
namespace {
struct GDir {
  std::vector<std::pair<std::string, u8>> entries;
  size_t pos = 0;
};
std::unordered_map<u64, GDir> g_dirs;
}  // namespace
STUB(opendir) {
  std::string hp = vfs::host_path(c.s(0));
  std::error_code ec;
  if (!std::filesystem::is_directory(hp, ec)) { rt::set_errno(E_NOENT); c.ret(0); return; }
  GDir d;
  d.entries.push_back({".", 4});
  d.entries.push_back({"..", 4});
  for (auto& e : std::filesystem::directory_iterator(hp, ec))
    d.entries.push_back({e.path().filename().string(), (u8)(e.is_directory() ? 4 : 8)});
  u64 h = heap::alloc(0x200);  // DIR* that also holds the dirent buffer
  g_dirs[h] = std::move(d);
  c.ret(h);
}
STUB(readdir) {
  auto it = g_dirs.find(c.x(0));
  if (it == g_dirs.end() || it->second.pos >= it->second.entries.size()) { c.ret(0); return; }
  auto& [name, type] = it->second.entries[it->second.pos++];
  u64 de = c.x(0);  // struct dirent { u64 ino; i64 off; u16 reclen; u8 type; char name[256]; }
  std::memset(ptr(de), 0, 280);
  wr<u64>(de, it->second.pos);
  wr<i64>(de + 8, (i64)it->second.pos);
  wr<u16>(de + 16, 280);
  wr<u8>(de + 18, type);
  strncpy_s(ptr<char>(de + 19), 256, name.c_str(), _TRUNCATE);
  c.ret(de);
}
STUB(closedir) {
  if (g_dirs.erase(c.x(0))) heap::release(c.x(0));
  c.ret(0);
}

// ======================= time =======================
static i64 qpc_ns() {
  static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (i64)((double)t.QuadPart * 1e9 / (double)freq.QuadPart);
}
static i64 realtime_ns() {
  FILETIME ft;
  GetSystemTimePreciseAsFileTime(&ft);
  i64 t = ((i64)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ll;
  return t * 100;
}
STUB(clock_gettime) {
  i64 ns = c.i(0) == 0 ? realtime_ns() : qpc_ns();
  wr<i64>(c.x(1), ns / 1000000000);
  wr<i64>(c.x(1) + 8, ns % 1000000000);
  c.ret(0);
}
STUB(gettimeofday) {
  i64 ns = realtime_ns();
  if (c.x(0)) { wr<i64>(c.x(0), ns / 1000000000); wr<i64>(c.x(0) + 8, (ns / 1000) % 1000000); }
  c.ret(0);
}
STUB(time) {
  i64 t = realtime_ns() / 1000000000;
  if (c.x(0)) wr<i64>(c.x(0), t);
  c.reti(t);
}
STUB(clock) { c.reti(qpc_ns() / 1000); }
STUB(difftime) { c.retd((double)((i64)c.x(0) - (i64)c.x(1))); }
STUB(nanosleep) {
  i64 ms = rd<i64>(c.x(0)) * 1000 + rd<i64>(c.x(0) + 8) / 1000000;
  Sleep((DWORD)std::max<i64>(ms, 0));
  c.ret(0);
}
STUB(sleep) { Sleep((DWORD)c.x(0) * 1000); c.ret(0); }
STUB(localtime_r) {
  __time64_t t = rd<i64>(c.x(0));
  std::tm h{};
  _localtime64_s(&h, &t);
  tm_from_host(c.x(1), h);
  c.ret(c.x(1));
}
STUB(localtime) {
  static u64 buf = rt::data_alloc(64);
  __time64_t t = rd<i64>(c.x(0));
  std::tm h{};
  _localtime64_s(&h, &t);
  tm_from_host(buf, h);
  c.ret(buf);
}
STUB(gmtime_r) {
  __time64_t t = rd<i64>(c.x(0));
  std::tm h{};
  _gmtime64_s(&h, &t);
  tm_from_host(c.x(1), h);
  c.ret(c.x(1));
}
STUB(mktime) {
  std::tm h{};
  tm_to_host(c.x(0), h);
  i64 r = _mktime64(&h);
  tm_from_host(c.x(0), h);
  c.reti(r);
}
STUB(timegm) {
  std::tm h{};
  tm_to_host(c.x(0), h);
  c.reti(_mkgmtime64(&h));
}
static void do_strftime(rt::Ctx& c) {
  std::tm h{};
  tm_to_host(c.x(3), h);
  c.ret(strftime(ptr<char>(c.x(0)), c.x(1), c.s(2), &h));
}
STUB(strftime) { do_strftime(c); }
STUB(strftime_l) { do_strftime(c); }

// ======================= process / system =======================
STUB(getpid) { c.ret(4242); }
STUB(gettid) { c.ret(4242); }
STUB(geteuid) { c.ret(10123); }
STUB(getenv) { c.ret(0); }
STUB(exit) { rt::quit(c.i(0)); }
STUB(_exit) { rt::quit(c.i(0)); }
STUB(abort) { rt::fatal("guest called abort() from %s", rt::sym(c.lr()).c_str()); }
STUB(__stack_chk_fail) { rt::fatal("stack smashing detected in %s", rt::sym(c.lr()).c_str()); }
STUB(android_set_abort_message) { rt::log("[abort message] %s", c.s(0)); }
STUB(__cxa_atexit) { c.ret(0); }
STUB(__cxa_finalize) {}
STUB(__register_atfork) { c.ret(0); }
STUB(__errno) { c.ret(rt::errno_addr()); }
STUB(kill) { c.ret(0); }
STUB(fork) { rt::set_errno(E_NOSYS); c.reti(-1); }
STUB(execl) { rt::set_errno(E_NOSYS); c.reti(-1); }
STUB(system) { c.reti(-1); }
STUB(waitpid) { rt::set_errno(E_NOSYS); c.reti(-1); }
STUB(alarm) { c.ret(0); }
STUB(setitimer) { c.ret(0); }
STUB(signal) { c.ret(0); }
STUB(sigaction) { c.ret(0); }
STUB(sigemptyset) { std::memset(ptr(c.x(0)), 0, 8); c.ret(0); }
STUB(sigfillset) { std::memset(ptr(c.x(0)), 0xFF, 8); c.ret(0); }
STUB(sigdelset) { c.ret(0); }
STUB(sigprocmask) { c.ret(0); }
STUB(pthread_sigmask) { c.ret(0); }
STUB(prctl) { c.ret(0); }
STUB(getpriority) { c.ret(0); }
STUB(setpriority) { c.ret(0); }
STUB(sched_yield) { SwitchToThread(); c.ret(0); }
STUB(getauxval) { c.ret(c.x(0) == 6 ? 4096 : 0); }
STUB(sysconf) {
  switch (c.i(0)) {
    case 0x06: c.ret(100); break;                          // _SC_CLK_TCK
    case 0x27: case 0x28: c.ret(4096); break;              // _SC_PAGESIZE
    case 0x60: case 0x61: c.ret(4); break;                 // _SC_NPROCESSORS_*
    case 0x62: c.ret(1u << 20); break;                     // _SC_PHYS_PAGES
    default: rt::log("[sysconf] unknown name 0x%x", c.i(0)); c.reti(-1); break;
  }
}
STUB(gethostname) { strncpy_s(ptr<char>(c.x(0)), c.x(1), "localhost", _TRUNCATE); c.ret(0); }
STUB(getpwuid_r) { wr<u64>(c.x(4), 0); c.ret(E_NOENT); }
STUB(tcgetattr) { c.reti(-1); }
STUB(tcsetattr) { c.reti(-1); }
STUB(openlog) {}
STUB(closelog) {}
STUB(syslog) { RegArgs a(c, 2); rt::log("[syslog] %s", gformat(c.s(1), a).c_str()); }
STUB(inotify_init) { rt::set_errno(E_NOSYS); c.reti(-1); }
STUB(inotify_add_watch) { rt::set_errno(E_NOSYS); c.reti(-1); }
STUB(getentropy) {
  for (u64 i = 0; i < c.x(1); i++) wr<u8>(c.x(0) + i, (u8)g_rng());
  c.ret(0);
}
STUB(syscall) {
  i64 nr = (i64)c.x(0);
  switch (nr) {
    case 178: c.ret(4242); break;  // gettid
    case 278:                      // getrandom(buf, len, flags)
      for (u64 i = 0; i < c.x(2); i++) wr<u8>(c.x(1) + i, (u8)g_rng());
      c.ret(c.x(2));
      break;
    case 98: {  // futex(uaddr, op, val, ...)
      int op = c.i(2) & 0x7F;
      if (op == 1 || op == 10) { c.ret(0); break; }  // WAKE / WAKE_BITSET
      rt::set_errno(E_AGAIN);
      c.reti(-1);
      break;
    }
    default:
      rt::log("[syscall] unhandled syscall %lld", nr);
      rt::set_errno(E_NOSYS);
      c.reti(-1);
  }
}

// ---- sorting (comparator is guest code) ----
STUB(qsort) {
  u64 base = c.x(0), n = c.x(1), sz = c.x(2), cmp = c.x(3);
  if (n < 2 || !sz) return;
  u64 scratch = heap::alloc(n * sz);
  std::memcpy(ptr(scratch), ptr(base), n * sz);
  std::vector<u64> idx(n);
  for (u64 i = 0; i < n; i++) idx[i] = i;
  std::stable_sort(idx.begin(), idx.end(), [&](u64 a, u64 b) {
    return (i32)rt::call(cmp, {scratch + a * sz, scratch + b * sz}) < 0;
  });
  for (u64 i = 0; i < n; i++) std::memcpy(ptr(base + i * sz), ptr(scratch + idx[i] * sz), sz);
  heap::release(scratch);
}
STUB(bsearch) {
  u64 key = c.x(0), base = c.x(1), n = c.x(2), sz = c.x(3), cmp = c.x(4);
  u64 lo = 0, hi = n;
  while (lo < hi) {
    u64 mid = (lo + hi) / 2;
    i32 r = (i32)rt::call(cmp, {key, base + mid * sz});
    if (r == 0) { c.ret(base + mid * sz); return; }
    if (r < 0) hi = mid; else lo = mid + 1;
  }
  c.ret(0);
}

// ---- setjmp / longjmp (register state lives in the guest jmp_buf) ----
static void save_jmp(rt::Ctx& c, u64 buf) {
  for (int i = 19; i <= 28; i++) wr<u64>(buf + 8ull * (i - 19), c.x(i));
  u64 v;
  uc_reg_read(c.uc, UC_ARM64_REG_X29, &v); wr<u64>(buf + 80, v);
  wr<u64>(buf + 88, c.lr());
  wr<u64>(buf + 96, c.sp());
  for (int i = 8; i <= 15; i++) { uc_reg_read(c.uc, UC_ARM64_REG_D0 + i, &v); wr<u64>(buf + 104 + 8ull * (i - 8), v); }
  c.ret(0);
}
static void load_jmp(rt::Ctx& c, u64 buf, i32 val) {
  for (int i = 19; i <= 28; i++) c.setx(i, rd<u64>(buf + 8ull * (i - 19)));
  u64 v = rd<u64>(buf + 80); uc_reg_write(c.uc, UC_ARM64_REG_X29, &v);
  v = rd<u64>(buf + 88); uc_reg_write(c.uc, UC_ARM64_REG_LR, &v);
  v = rd<u64>(buf + 96); uc_reg_write(c.uc, UC_ARM64_REG_SP, &v);
  for (int i = 8; i <= 15; i++) { v = rd<u64>(buf + 104 + 8ull * (i - 8)); uc_reg_write(c.uc, UC_ARM64_REG_D0 + i, &v); }
  c.ret((u64)(u32)(val ? val : 1));
}
STUB(setjmp) { save_jmp(c, c.x(0)); }
STUB(sigsetjmp) { save_jmp(c, c.x(0)); }
STUB(longjmp) { load_jmp(c, c.x(0), c.i(1)); }
STUB(siglongjmp) { load_jmp(c, c.x(0), c.i(1)); }

// ======================= dynamic linker =======================
STUB(dlopen) {
  if (rt::trace() || true) rt::log("[dl] dlopen(%s)", c.x(0) ? c.s(0) : "NULL");
  c.ret(0x1000);
}
STUB(dlclose) { c.ret(0); }
STUB(dlerror) { c.ret(0); }
STUB(dlsym) {
  std::string name = c.s(1);
  u64 a = elf::find_export(name);
  if (!a && rt::has_handler(name)) a = rt::stub_for(name);
  if (!a) rt::log("[dl] dlsym(%s) -> not found", name.c_str());
  c.ret(a);
}
STUB(dl_iterate_phdr) {
  static u64 info = 0, name = 0;
  const elf::Image& img = elf::image();
  if (!info) { info = rt::data_alloc(64); name = rt::data_str("libcocos2dcpp.so"); }
  wr<u64>(info, img.base);
  wr<u64>(info + 8, name);
  wr<u64>(info + 16, img.phdr);
  wr<u16>(info + 24, img.phnum);
  wr<u64>(info + 32, 1);
  c.ret(rt::call(c.x(0), {info, 64, c.x(1)}));
}

// ======================= pthreads (single guest thread for now) =======================
STUB(pthread_self) { c.ret(rt::tls()); }
STUB(pthread_equal) { c.ret(c.x(0) == c.x(1)); }
STUB(pthread_once) {
  u64 once = c.x(0);
  if (rd<i32>(once) == 0) {
    wr<i32>(once, 1);
    rt::call(c.x(1), {});
    wr<i32>(once, 2);
  }
  c.ret(0);
}
STUB(pthread_key_create) { wr<u32>(c.x(0), g_next_key++); c.ret(0); }
STUB(pthread_key_delete) { g_tls_values.erase((u32)c.x(0)); c.ret(0); }
STUB(pthread_getspecific) {
  auto it = g_tls_values.find((u32)c.x(0));
  c.ret(it == g_tls_values.end() ? 0 : it->second);
}
STUB(pthread_setspecific) { g_tls_values[(u32)c.x(0)] = c.x(1); c.ret(0); }
STUB(pthread_create) {
  rt::log("[thread] pthread_create(start=%s, arg=0x%llx) refused for now", rt::sym(c.x(2)).c_str(), c.x(3));
  c.ret(E_AGAIN);
}
#define OK0(n) STUB(n) { c.ret(0); }
OK0(pthread_detach) OK0(pthread_join) OK0(pthread_setname_np)
OK0(pthread_attr_init) OK0(pthread_attr_destroy) OK0(pthread_attr_setstacksize)
OK0(pthread_attr_setschedpolicy) OK0(pthread_attr_setschedparam)
OK0(pthread_mutex_init) OK0(pthread_mutex_destroy) OK0(pthread_mutex_lock) OK0(pthread_mutex_unlock) OK0(pthread_mutex_trylock)
OK0(pthread_mutexattr_init) OK0(pthread_mutexattr_destroy) OK0(pthread_mutexattr_settype)
OK0(pthread_cond_init) OK0(pthread_cond_destroy) OK0(pthread_cond_signal) OK0(pthread_cond_broadcast) OK0(pthread_cond_wait)
OK0(pthread_condattr_init) OK0(pthread_condattr_destroy) OK0(pthread_condattr_setclock)
OK0(pthread_rwlock_init) OK0(pthread_rwlock_destroy) OK0(pthread_rwlock_rdlock) OK0(pthread_rwlock_wrlock) OK0(pthread_rwlock_unlock)
STUB(pthread_cond_timedwait) { c.ret(E_TIMEDOUT); }
STUB(pthread_getschedparam) { wr<i32>(c.x(1), 0); wr<i32>(c.x(2), 0); c.ret(0); }

// ======================= network: always offline =======================
STUB(socket) { rt::set_errno(E_ACCES); c.reti(-1); }
STUB(socketpair) { rt::set_errno(E_ACCES); c.reti(-1); }
#define NET_FAIL(n) STUB(n) { rt::set_errno(E_NETUNREACH); c.reti(-1); }
NET_FAIL(connect) NET_FAIL(bind) NET_FAIL(listen) NET_FAIL(accept) NET_FAIL(send) NET_FAIL(sendto)
NET_FAIL(recv) NET_FAIL(recvfrom) NET_FAIL(getsockopt) NET_FAIL(setsockopt) NET_FAIL(getpeername) NET_FAIL(getsockname)
STUB(getaddrinfo) {
  rt::log("[net] getaddrinfo(%s) blocked (offline)", c.x(0) ? c.s(0) : "NULL");
  c.ret(4);  // EAI_FAIL
}
STUB(freeaddrinfo) {}
STUB(inet_pton) { c.ret(0); }
STUB(inet_ntop) { c.ret(0); }
STUB(if_nametoindex) { c.ret(0); }
STUB(poll) { if (c.i(2) > 0) Sleep((DWORD)c.i(2)); c.ret(0); }

// ======================= weak hooks that must exist =======================
STUB(__gcov_dump) {}
STUB(__gcov_flush) {}
STUB(ZSTD_trace_decompress_begin) { c.ret(0); }
STUB(ZSTD_trace_decompress_end) {}
