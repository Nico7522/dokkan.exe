// Loads an AArch64 ELF shared object into the guest arena and links its imports.
#pragma once
#include <string>
#include <unordered_map>

#include "runtime.h"

namespace elf {
struct Image {
  u64 base = 0, size = 0;
  u64 phdr = 0;
  u16 phnum = 0;
  u64 init_array = 0, init_count = 0;
  u64 init_fn = 0;
  std::unordered_map<std::string, u64> exports;
};
void load(const std::string& path);
const Image& image();
u64 find_export(const std::string& name);
}  // namespace elf
