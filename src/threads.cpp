// pthreads and futex on top of the runtime's global lock.
// Every guest-visible sync object is plain data in guest memory; it is only
// touched while holding the global lock, so no host atomics are needed.
#include <windows.h>

#include <chrono>

#include "runtime.h"

using rt::rd;
using rt::wr;

namespace {
enum { E_AGAIN = 11, E_BUSY = 16, E_INVAL = 22, E_DEADLK = 35, E_TIMEDOUT = 110 };

i64 now_ns(int clock) {
  if (clock == 0) {  // CLOCK_REALTIME
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    return (((i64)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ll) * 100;
  }
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ms until an absolute timespec on the given clock
i64 ms_until(u64 ts, int clock) {
  i64 deadline = rd<i64>(ts) * 1000000000ll + rd<i64>(ts + 8);
  i64 d = (deadline - now_ns(clock)) / 1000000;
  return d < 0 ? 0 : d;
}

// ---- mutex: [0] u32 state (bit0 locked, bits14-15 type), [4] u32 owner tid, [8] u32 count ----
u32 mtype(u64 m) { return (rd<u32>(m) >> 14) & 3; }
bool mlocked(u64 m) { return rd<u32>(m) & 1; }

int mutex_lock(u64 m, bool try_only) {
  u32 me = (u32)rt::tid();
  if (mlocked(m) && rd<u32>(m + 4) == me) {
    if (mtype(m) == 1) { wr<u32>(m + 8, rd<u32>(m + 8) + 1); return 0; }
    if (mtype(m) == 2) return E_DEADLK;
  }
  if (mlocked(m)) {
    if (try_only) return E_BUSY;
    rt::block_until([m] { return !mlocked(m); });
  }
  wr<u32>(m, rd<u32>(m) | 1);
  wr<u32>(m + 4, me);
  wr<u32>(m + 8, 1);
  return 0;
}

int mutex_unlock(u64 m) {
  if (!mlocked(m)) return 0;
  if (mtype(m) == 1) {
    u32 n = rd<u32>(m + 8);
    if (n > 1) { wr<u32>(m + 8, n - 1); return 0; }
  }
  wr<u32>(m, rd<u32>(m) & ~1u);
  wr<u32>(m + 4, 0);
  wr<u32>(m + 8, 0);
  rt::notify();
  return 0;
}

// ---- cond: [0] u32 sequence, [4] u32 clock ----
int cond_wait(u64 cv, u64 m, i64 timeout_ms) {
  u32 seq = rd<u32>(cv);
  mutex_unlock(m);
  bool ok = rt::block_until([cv, seq] { return rd<u32>(cv) != seq; }, timeout_ms);
  mutex_lock(m, false);
  return ok ? 0 : E_TIMEDOUT;
}

u32 g_futex_gen = 0;
u32 g_next_key = 1;
}  // namespace

STUB(pthread_create) {
  u64 attr = c.x(1);
  u64 stack = attr ? rd<u64>(attr + 16) : 0;
  u64 thr = rt::spawn(c.x(2), c.x(3), stack ? stack : (2u << 20));
  wr<u64>(c.x(0), thr);
  if (rt::trace()) rt::log("[thread] t%d created thread start=%s", rt::tid(), rt::sym(c.x(2)).c_str());
  c.ret(0);
}
STUB(pthread_join) {
  u64 thr = c.x(0), rv = 0;
  rt::block_until([thr] { return rt::thread_finished(thr, nullptr); });
  rt::thread_finished(thr, &rv);
  if (c.x(1)) wr<u64>(c.x(1), rv);
  c.ret(0);
}
STUB(pthread_detach) { c.ret(0); }
STUB(pthread_self) { c.ret(rt::tls()); }
STUB(pthread_equal) { c.ret(c.x(0) == c.x(1)); }
STUB(pthread_setname_np) { c.ret(0); }
STUB(pthread_getschedparam) { wr<i32>(c.x(1), 0); wr<i32>(c.x(2), 0); c.ret(0); }

// pthread_attr_t: u32 flags, void* stack_base, size_t stack_size (+16), guard, policy, priority
STUB(pthread_attr_init) { std::memset(rt::ptr(c.x(0)), 0, 56); wr<u64>(c.x(0) + 16, 1u << 20); c.ret(0); }
STUB(pthread_attr_destroy) { c.ret(0); }
STUB(pthread_attr_setstacksize) { wr<u64>(c.x(0) + 16, c.x(1)); c.ret(0); }
STUB(pthread_attr_setschedpolicy) { c.ret(0); }
STUB(pthread_attr_setschedparam) { c.ret(0); }

STUB(pthread_once) {
  u64 once = c.x(0);
  i32 st = rd<i32>(once);
  if (st == 0) {
    wr<i32>(once, 1);
    rt::call(c.x(1), {});
    wr<i32>(once, 2);
    rt::notify();
  } else if (st == 1) {
    rt::block_until([once] { return rd<i32>(once) == 2; });
  }
  c.ret(0);
}

STUB(pthread_key_create) { wr<u32>(c.x(0), g_next_key++); c.ret(0); }
STUB(pthread_key_delete) { c.ret(0); }
STUB(pthread_getspecific) { c.ret(rt::key_get((u32)c.x(0))); }
STUB(pthread_setspecific) { rt::key_set((u32)c.x(0), c.x(1)); c.ret(0); }

STUB(pthread_mutexattr_init) { wr<i32>(c.x(0), 0); c.ret(0); }
STUB(pthread_mutexattr_destroy) { c.ret(0); }
STUB(pthread_mutexattr_settype) { wr<i32>(c.x(0), c.i(1)); c.ret(0); }
STUB(pthread_mutex_init) {
  u32 type = c.x(1) ? (u32)rd<i32>(c.x(1)) & 3 : 0;
  std::memset(rt::ptr(c.x(0)), 0, 16);
  wr<u32>(c.x(0), type << 14);
  c.ret(0);
}
STUB(pthread_mutex_destroy) { c.ret(0); }
STUB(pthread_mutex_lock) { c.ret(mutex_lock(c.x(0), false)); }
STUB(pthread_mutex_trylock) { c.ret(mutex_lock(c.x(0), true)); }
STUB(pthread_mutex_unlock) { c.ret(mutex_unlock(c.x(0))); }

STUB(pthread_condattr_init) { wr<i64>(c.x(0), 0); c.ret(0); }
STUB(pthread_condattr_destroy) { c.ret(0); }
STUB(pthread_condattr_setclock) { wr<i64>(c.x(0), c.i(1)); c.ret(0); }
STUB(pthread_cond_init) {
  wr<u32>(c.x(0), 0);
  wr<u32>(c.x(0) + 4, c.x(1) ? (u32)rd<i64>(c.x(1)) : 0);
  c.ret(0);
}
STUB(pthread_cond_destroy) { c.ret(0); }
STUB(pthread_cond_wait) { c.ret(cond_wait(c.x(0), c.x(1), -1)); }
STUB(pthread_cond_timedwait) {
  u64 cv = c.x(0);
  c.ret(cond_wait(cv, c.x(1), ms_until(c.x(2), (int)rd<u32>(cv + 4))));
}
STUB(pthread_cond_signal) { wr<u32>(c.x(0), rd<u32>(c.x(0)) + 1); rt::notify(); c.ret(0); }
STUB(pthread_cond_broadcast) { wr<u32>(c.x(0), rd<u32>(c.x(0)) + 1); rt::notify(); c.ret(0); }

// rwlock: [0] i32 readers, [4] u32 writer tid
STUB(pthread_rwlock_init) { std::memset(rt::ptr(c.x(0)), 0, 8); c.ret(0); }
STUB(pthread_rwlock_destroy) { c.ret(0); }
STUB(pthread_rwlock_rdlock) {
  u64 l = c.x(0);
  rt::block_until([l] { return rd<u32>(l + 4) == 0; });
  wr<i32>(l, rd<i32>(l) + 1);
  c.ret(0);
}
STUB(pthread_rwlock_wrlock) {
  u64 l = c.x(0);
  rt::block_until([l] { return rd<u32>(l + 4) == 0 && rd<i32>(l) == 0; });
  wr<u32>(l + 4, (u32)rt::tid());
  c.ret(0);
}
STUB(pthread_rwlock_unlock) {
  u64 l = c.x(0);
  if (rd<u32>(l + 4) == (u32)rt::tid()) wr<u32>(l + 4, 0);
  else if (rd<i32>(l) > 0) wr<i32>(l, rd<i32>(l) - 1);
  rt::notify();
  c.ret(0);
}

STUB(sched_yield) { rt::yield(); c.ret(0); }
STUB(gettid) { c.ret(rt::tid()); }
STUB(nanosleep) {
  rt::sleep_ms(rd<i64>(c.x(0)) * 1000 + rd<i64>(c.x(0) + 8) / 1000000);
  c.ret(0);
}
STUB(sleep) { rt::sleep_ms((i64)c.x(0) * 1000); c.ret(0); }
STUB(poll) { if (c.i(2) > 0) rt::sleep_ms(c.i(2)); c.ret(0); }

STUB(syscall) {
  i64 nr = (i64)c.x(0);
  switch (nr) {
    case 178: c.ret(rt::tid()); return;  // gettid
    case 278:                            // getrandom(buf, len, flags)
      for (u64 i = 0; i < c.x(2); i++) wr<u8>(c.x(1) + i, (u8)(rand() ^ (i * 131)));
      c.ret(c.x(2));
      return;
    case 98: {  // futex(uaddr, op, val, timeout, ...)
      u64 addr = c.x(1);
      int op = c.i(2) & 0x7F;
      u32 val = (u32)c.x(3);
      if (op == 1 || op == 10) {  // FUTEX_WAKE(_BITSET)
        g_futex_gen++;
        rt::notify();
        c.ret(val);
        return;
      }
      if (op == 0 || op == 9) {  // FUTEX_WAIT(_BITSET)
        if (rd<u32>(addr) != val) { rt::set_errno(E_AGAIN); c.reti(-1); return; }
        u64 ts = c.x(4);
        i64 timeout = -1;
        if (ts) timeout = op == 0 ? rd<i64>(ts) * 1000 + rd<i64>(ts + 8) / 1000000 : ms_until(ts, 1);
        u32 gen = g_futex_gen;
        bool ok = rt::block_until([addr, val, gen] { return g_futex_gen != gen || rd<u32>(addr) != val; }, timeout);
        if (!ok) { rt::set_errno(E_TIMEDOUT); c.reti(-1); return; }
        c.ret(0);
        return;
      }
      rt::log("[futex] unsupported op %d", op);
      rt::set_errno(E_INVAL);
      c.reti(-1);
      return;
    }
    default:
      rt::log("[syscall] unhandled syscall %lld", nr);
      rt::set_errno(38);
      c.reti(-1);
  }
}
