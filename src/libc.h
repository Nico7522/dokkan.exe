#pragma once
#include <string>

#include "runtime.h"

namespace libc {
void init();
u64 data_symbol(const std::string& name);  // address for imported data objects (__sF, stdout...), 0 if not data
}  // namespace libc
