// liblog, libandroid (AAssetManager) and system properties.
#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <filesystem>
#include <unordered_map>
#include <vector>

#include "gformat.h"
#include "heap.h"
#include "vfs.h"

using rt::ptr;
using rt::rd;
using rt::wr;

namespace {

void android_log(int prio, const char* tag, const std::string& msg) {
  static const char* L = "??VDIWEFS";
  char p = prio >= 0 && prio <= 8 ? L[prio] : '?';
  std::string m = msg;
  while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
  rt::log("[%c/%s] %s", p, tag ? tag : "", m.c_str());
}

struct Asset {
  FILE* f;
  i64 len;
};
std::unordered_map<u64, Asset> g_assets;

struct AssetDir {
  std::vector<std::string> files;
  size_t pos = 0;
  u64 name_buf = 0;
};
std::unordered_map<u64, AssetDir> g_asset_dirs;

}  // namespace

// ---- liblog ----
STUB(__android_log_print) { RegArgs a(c, 3); android_log(c.i(0), c.s(1), gformat(c.s(2), a)); c.ret(1); }
STUB(__android_log_vprint) { VaArgs a(c.x(3)); android_log(c.i(0), c.s(1), gformat(c.s(2), a)); c.ret(1); }
STUB(__android_log_write) { android_log(c.i(0), c.s(1), c.s(2)); c.ret(1); }

// ---- system properties ----
STUB(__system_property_get) {
  static const std::unordered_map<std::string, std::string> props = {
      {"ro.build.version.sdk", "33"},       {"ro.build.version.release", "13"},
      {"ro.product.model", "Pixel 7"},       {"ro.product.manufacturer", "Google"},
      {"ro.product.brand", "google"},        {"ro.product.cpu.abi", "arm64-v8a"},
      {"ro.hardware", "windows"},            {"ro.build.fingerprint", "google/panther/panther:13/TQ3A/1:user/release-keys"},
      {"ro.debuggable", "0"},                {"ro.secure", "1"},
  };
  auto it = props.find(c.s(0));
  std::string v = it == props.end() ? "" : it->second;
  std::memcpy(ptr(c.x(1)), v.c_str(), v.size() + 1);
  if (rt::trace()) rt::log("[prop] %s -> '%s'", c.s(0), v.c_str());
  c.ret(v.size());
}

// ---- AAssetManager: served from the extracted APK assets folder ----
STUB(AAssetManager_fromJava) {
  static u64 mgr = rt::data_alloc(64);
  c.ret(mgr);
}
STUB(AAssetManager_open) {
  std::string hp = vfs::asset_path(c.s(1));
  FILE* f = fopen(hp.c_str(), "rb");
  static std::unordered_map<std::string, int> missing;
  if (rt::trace() || (!f && missing[c.s(1)]++ == 0)) rt::log("[asset] open(%s) -> %s", c.s(1), f ? "ok" : "missing");
  if (!f) { c.ret(0); return; }
  _fseeki64(f, 0, SEEK_END);
  i64 len = _ftelli64(f);
  _fseeki64(f, 0, SEEK_SET);
  u64 h = heap::alloc(32);
  g_assets[h] = {f, len};
  c.ret(h);
}
STUB(AAsset_read) {
  auto it = g_assets.find(c.x(0));
  c.reti(it == g_assets.end() ? -1 : (i64)fread(ptr(c.x(1)), 1, c.x(2), it->second.f));
}
STUB(AAsset_seek) {
  auto it = g_assets.find(c.x(0));
  if (it == g_assets.end() || _fseeki64(it->second.f, (i64)c.x(1), c.i(2))) { c.reti(-1); return; }
  c.reti(_ftelli64(it->second.f));
}
STUB(AAsset_getLength) { auto it = g_assets.find(c.x(0)); c.reti(it == g_assets.end() ? 0 : it->second.len); }
STUB(AAsset_getLength64) { auto it = g_assets.find(c.x(0)); c.reti(it == g_assets.end() ? 0 : it->second.len); }
STUB(AAsset_close) {
  auto it = g_assets.find(c.x(0));
  if (it == g_assets.end()) return;
  fclose(it->second.f);
  g_assets.erase(it);
  heap::release(c.x(0));
}
STUB(AAsset_openFileDescriptor64) {
  // Assets are plain files here, so the descriptor covers the whole file (start 0).
  auto it = g_assets.find(c.x(0));
  if (it == g_assets.end()) { c.reti(-1); return; }
  int fd = _dup(_fileno(it->second.f));
  _lseeki64(fd, 0, SEEK_SET);
  wr<i64>(c.x(1), 0);
  wr<i64>(c.x(2), it->second.len);
  c.reti(fd);
}
STUB(AAssetManager_openDir) {
  std::string hp = vfs::asset_path(c.s(1));
  AssetDir d;
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator(hp, ec))
    if (e.is_regular_file()) d.files.push_back(e.path().filename().string());
  d.name_buf = heap::alloc(512);
  u64 h = heap::alloc(16);
  g_asset_dirs[h] = std::move(d);
  c.ret(h);
}
STUB(AAssetDir_getNextFileName) {
  auto it = g_asset_dirs.find(c.x(0));
  if (it == g_asset_dirs.end() || it->second.pos >= it->second.files.size()) { c.ret(0); return; }
  auto& d = it->second;
  strncpy_s(ptr<char>(d.name_buf), 512, d.files[d.pos++].c_str(), _TRUNCATE);
  c.ret(d.name_buf);
}
STUB(AAssetDir_close) {
  auto it = g_asset_dirs.find(c.x(0));
  if (it == g_asset_dirs.end()) return;
  heap::release(it->second.name_buf);
  g_asset_dirs.erase(it);
  heap::release(c.x(0));
}
