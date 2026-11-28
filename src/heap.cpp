#include "heap.h"

#include <map>
#include <mutex>
#include <vector>

namespace heap {
namespace {

constexpr u32 MAGIC = 0xA110C8ED, MAGIC_ALIGNED = 0xA1196ED0, MAGIC_FREE = 0xF4EEF4EE;
struct Hdr {
  u64 cap;  // usable bytes, or (for aligned blocks) the underlying allocation
  u32 magic;
  u32 cls;
};
static_assert(sizeof(Hdr) == 16);

constexpr int NSMALL = 64;  // 16..1024 in steps of 16
std::recursive_mutex g_mtx;
u64 g_base, g_cur, g_end;
std::vector<u64> g_small[NSMALL];
std::map<u64, std::vector<u64>> g_big;

Hdr* hdr(u64 p) { return rt::ptr<Hdr>(p - 16); }

u64 round_cap(u64 n, int& cls) {
  if (n == 0) n = 1;
  if (n <= 1024) {
    cls = (int)((n + 15) / 16) - 1;
    return (u64)(cls + 1) * 16;
  }
  cls = -1;
  if (n <= (1u << 20)) {
    u64 c = 2048;
    while (c < n) c <<= 1;
    return c;
  }
  return (n + 0xFFFF) & ~0xFFFFull;
}

u64 bump(u64 cap) {
  u64 p = g_cur;
  g_cur = (g_cur + 16 + cap + 15) & ~15ull;
  if (g_cur > g_end) rt::fatal("guest heap exhausted (requested %llu bytes)", cap);
  return p + 16;
}

}  // namespace

void init(u64 base, u64 size) {
  g_base = g_cur = base;
  g_end = base + size;
}

bool owns(u64 p) { return p >= g_base + 16 && p < g_end; }

u64 alloc(u64 size) {
  std::lock_guard<std::recursive_mutex> l(g_mtx);
  int cls;
  u64 cap = round_cap(size, cls), u = 0;
  if (cls >= 0 && !g_small[cls].empty()) {
    u = g_small[cls].back();
    g_small[cls].pop_back();
  } else if (cls < 0) {
    auto it = g_big.find(cap);
    if (it != g_big.end() && !it->second.empty()) {
      u = it->second.back();
      it->second.pop_back();
    }
  }
  if (u && hdr(u)->magic != MAGIC_FREE) rt::log("[heap] free-list block 0x%llx was modified while free (magic %08x)", u, hdr(u)->magic);
  if (!u) u = bump(cap);
  Hdr* h = hdr(u);
  h->cap = cap;
  h->magic = MAGIC;
  h->cls = (u32)cls;
  return u;
}

u64 alloc_aligned(u64 align, u64 size) {
  if (align <= 16) return alloc(size);
  u64 raw = alloc(size + align + 16);
  u64 q = (raw + 16 + align - 1) & ~(align - 1);
  Hdr* h = hdr(q);
  h->cap = raw;
  h->magic = MAGIC_ALIGNED;
  h->cls = 0;
  return q;
}

void release(u64 p) {
  if (!p) return;
  std::lock_guard<std::recursive_mutex> l(g_mtx);
  if (!owns(p)) {
    rt::log("[heap] free of foreign pointer 0x%llx ignored", p);
    return;
  }
  Hdr* h = hdr(p);
  if (h->magic == MAGIC_ALIGNED) {
    u64 raw = h->cap;
    h->magic = MAGIC_FREE;
    release(raw);
    return;
  }
  if (h->magic != MAGIC) {
    rt::log("[heap] %s 0x%llx (magic %08x)", h->magic == MAGIC_FREE ? "DOUBLE FREE" : "bad free", p, h->magic);
    return;
  }
  h->magic = MAGIC_FREE;
  int cls = (int)h->cls;
  if (cls >= 0 && cls < NSMALL)
    g_small[cls].push_back(p);
  else
    g_big[h->cap].push_back(p);
}

u64 usable(u64 p) {
  if (!p) return 0;
  Hdr* h = hdr(p);
  if (h->magic == MAGIC_ALIGNED) return usable(h->cap) - (p - h->cap);
  return h->magic == MAGIC ? h->cap : 0;
}

u64 resize(u64 p, u64 size) {
  if (!p) return alloc(size);
  u64 have = usable(p);
  if (have >= size && size > 0) return p;
  u64 n = alloc(size);
  std::memcpy(rt::ptr(n), rt::ptr(p), have < size ? have : size);
  release(p);
  return n;
}

}  // namespace heap
