#include "elf_loader.h"

#include <algorithm>
#include <fstream>
#include <vector>

#include "libc.h"

namespace elf {
namespace {

#pragma pack(push, 1)
struct Ehdr {
  u8 ident[16];
  u16 type, machine;
  u32 version;
  u64 entry, phoff, shoff;
  u32 flags;
  u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct Phdr {
  u32 type, flags;
  u64 offset, vaddr, paddr, filesz, memsz, align;
};
struct Shdr {
  u32 name, type;
  u64 flags, addr, offset, size;
  u32 link, info;
  u64 addralign, entsize;
};
struct Sym {
  u32 name;
  u8 info, other;
  u16 shndx;
  u64 value, size;
};
struct Rela {
  u64 offset, info;
  i64 addend;
};
struct Dyn {
  i64 tag;
  u64 val;
};
#pragma pack(pop)

enum : i64 { DT_NULL = 0, DT_PLTRELSZ = 2, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8,
             DT_INIT = 12, DT_JMPREL = 23, DT_INIT_ARRAY = 25, DT_INIT_ARRAYSZ = 27 };
enum : u32 { R_AARCH64_NONE = 0, R_AARCH64_ABS64 = 257, R_AARCH64_GLOB_DAT = 1025,
             R_AARCH64_JUMP_SLOT = 1026, R_AARCH64_RELATIVE = 1027 };

Image g_img;

}  // namespace

const Image& image() { return g_img; }

u64 find_export(const std::string& name) {
  auto it = g_img.exports.find(name);
  return it == g_img.exports.end() ? 0 : it->second;
}

void load(const std::string& path) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) rt::fatal("cannot open %s", path.c_str());
  std::vector<u8> file((size_t)f.tellg());
  f.seekg(0);
  f.read(reinterpret_cast<char*>(file.data()), (std::streamsize)file.size());

  Ehdr eh;
  std::memcpy(&eh, file.data(), sizeof eh);
  if (std::memcmp(eh.ident, "\x7f" "ELF", 4) != 0 || eh.ident[4] != 2 || eh.machine != 183)
    rt::fatal("%s is not an AArch64 ELF64 file", path.c_str());

  const u64 base = rt::IMAGE_BASE;
  u64 top = 0, dyn_addr = 0;
  auto ph = reinterpret_cast<const Phdr*>(file.data() + eh.phoff);
  for (int i = 0; i < eh.phnum; i++) {
    if (ph[i].type == 1) {  // PT_LOAD
      if (ph[i].vaddr + ph[i].memsz > rt::IMAGE_MAX) rt::fatal("segment too large for image area");
      std::memcpy(rt::ptr(base + ph[i].vaddr), file.data() + ph[i].offset, ph[i].filesz);
      top = std::max(top, ph[i].vaddr + ph[i].memsz);
    } else if (ph[i].type == 2) {  // PT_DYNAMIC
      dyn_addr = ph[i].vaddr;
    }
  }
  g_img.base = base;
  g_img.size = (top + 0xFFF) & ~0xFFFull;
  g_img.phdr = base + eh.phoff;
  g_img.phnum = eh.phnum;
  rt::set_image(base, g_img.size);

  // Number of dynamic symbols, from the section headers.
  u64 nsyms = 0;
  auto sh = reinterpret_cast<const Shdr*>(file.data() + eh.shoff);
  for (int i = 0; i < eh.shnum; i++)
    if (sh[i].type == 11) nsyms = sh[i].size / sizeof(Sym);  // SHT_DYNSYM

  u64 symtab = 0, strtab = 0, rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0;
  for (auto d = rt::ptr<Dyn>(base + dyn_addr); d->tag != DT_NULL; d++) {
    switch (d->tag) {
      case DT_SYMTAB: symtab = base + d->val; break;
      case DT_STRTAB: strtab = base + d->val; break;
      case DT_RELA: rela = base + d->val; break;
      case DT_RELASZ: relasz = d->val; break;
      case DT_JMPREL: jmprel = base + d->val; break;
      case DT_PLTRELSZ: pltrelsz = d->val; break;
      case DT_INIT_ARRAY: g_img.init_array = base + d->val; break;
      case DT_INIT_ARRAYSZ: g_img.init_count = d->val / 8; break;
      case DT_INIT: g_img.init_fn = base + d->val; break;
      default: break;
    }
  }

  auto syms = rt::ptr<Sym>(symtab);
  for (u64 i = 1; i < nsyms; i++)
    if (syms[i].shndx != 0 && syms[i].name) g_img.exports[rt::ptr<char>(strtab + syms[i].name)] = base + syms[i].value;

  std::vector<u64> resolved(nsyms, 0);
  u64 imports = 0;
  auto resolve = [&](u32 idx) -> u64 {
    if (idx >= nsyms) rt::fatal("bad symbol index %u", idx);
    if (resolved[idx]) return resolved[idx];
    const Sym& s = syms[idx];
    const char* name = rt::ptr<char>(strtab + s.name);
    u64 v;
    if (s.shndx != 0) {
      v = base + s.value;
    } else if ((v = libc::data_symbol(name)) != 0) {
      imports++;
    } else if ((s.info & 0xF) == 1) {  // STT_OBJECT we know nothing about
      rt::log("[elf] unknown data import %s, giving it 256 zero bytes", name);
      v = rt::data_alloc(256);
    } else {
      v = rt::stub_for(name);
      imports++;
    }
    return resolved[idx] = v;
  };

  u64 nrel = 0;
  auto apply = [&](u64 tab, u64 bytes) {
    for (auto r = rt::ptr<Rela>(tab), e = rt::ptr<Rela>(tab + bytes); r < e; r++, nrel++) {
      u32 type = (u32)r->info, si = (u32)(r->info >> 32);
      u64 where = base + r->offset;
      switch (type) {
        case R_AARCH64_NONE: break;
        case R_AARCH64_RELATIVE: rt::wr<u64>(where, base + r->addend); break;
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_JUMP_SLOT:
        case R_AARCH64_ABS64: rt::wr<u64>(where, resolve(si) + r->addend); break;
        default: rt::fatal("unsupported relocation type %u at 0x%llx", type, r->offset);
      }
    }
  };
  apply(rela, relasz);
  apply(jmprel, pltrelsz);

  rt::log("[elf] loaded %s: %llu MB, %llu relocations, %llu imports, %zu exports, %llu constructors",
          path.c_str(), g_img.size >> 20, nrel, imports, g_img.exports.size(), g_img.init_count);
}

}  // namespace elf
