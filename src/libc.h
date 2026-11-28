#pragma once
#include <string>

#include "runtime.h"

namespace libc {
void init();
u64 data_symbol(const std::string& name);  // address for imported data objects (__sF, stdout...), 0 if not data
}  // namespace libc

namespace sles {
u64 interface_id(const std::string& name);  // storage for SL_IID_* constants
}
