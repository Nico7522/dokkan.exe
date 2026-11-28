// Guest heap allocator living inside the shared arena.
#pragma once
#include "runtime.h"

namespace heap {
void init(u64 base, u64 size);
u64 alloc(u64 size);
u64 alloc_aligned(u64 align, u64 size);
void release(u64 p);
u64 resize(u64 p, u64 size);
u64 usable(u64 p);
bool owns(u64 p);
}  // namespace heap
