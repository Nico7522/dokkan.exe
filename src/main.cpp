// dokkan_loader: runs the Android build of libcocos2dcpp.so on Windows by
// emulating its AArch64 code and replacing the Android system libraries.
#include <string>

#include "elf_loader.h"
#include "jni.h"
#include "libc.h"
#include "runtime.h"
#include "vfs.h"

int main(int argc, char** argv) {
  std::string so = "../extrait_depuis_xapk/config.arm64_v8a/lib/arm64-v8a/libcocos2dcpp.so";
  std::string assets = "../extrait_depuis_xapk/com.bandainamcogames.dbzdokkanww/assets";
  std::string sandbox = "sandbox";
  for (int i = 1; i + 1 < argc; i += 2) {
    std::string k = argv[i];
    if (k == "--so") so = argv[i + 1];
    else if (k == "--assets") assets = argv[i + 1];
    else if (k == "--sandbox") sandbox = argv[i + 1];
  }

  rt::init();
  vfs::init(sandbox, assets);
  libc::init();
  jni::init();
  elf::load(so);

  const elf::Image& img = elf::image();
  u64 argvp = rt::data_alloc(16), envp = rt::data_alloc(16);
  if (img.init_fn) rt::call(img.init_fn, {0, argvp, envp});
  rt::log("[boot] running %llu static constructors", img.init_count);
  for (u64 i = 0; i < img.init_count; i++) {
    u64 fn = rt::rd<u64>(img.init_array + 8 * i);
    if (fn == 0 || fn == ~0ull) continue;
    rt::call(fn, {0, argvp, envp});
  }
  rt::log("[boot] static constructors done");

  u64 onload = elf::find_export("JNI_OnLoad");
  if (!onload) rt::fatal("JNI_OnLoad not exported");
  u64 ver = rt::call(onload, {jni::vm(), 0});
  rt::log("[boot] JNI_OnLoad returned 0x%llx", ver);

  rt::dump_stats();
  return 0;
}
