#include "vfs.h"

#include <filesystem>

#include "runtime.h"

namespace fs = std::filesystem;

namespace vfs {

const char* const PACKAGE = "com.bandainamcogames.dbzdokkanww";

namespace {
std::string g_sandbox, g_assets;

bool has_prefix(const std::string& s, const std::string& pre) {
  return s.compare(0, pre.size(), pre) == 0 && (s.size() == pre.size() || s[pre.size()] == '/');
}
}  // namespace

void init(const std::string& sandbox, const std::string& assets) {
  g_sandbox = fs::absolute(sandbox).generic_string();
  g_assets = fs::absolute(assets).generic_string();
  if (!fs::is_directory(g_assets)) rt::fatal("assets folder not found: %s", g_assets.c_str());
  std::string pkg = PACKAGE;
  for (const char* d : {"data/files", "data/cache", "data/databases", "data/shared_prefs", "data/code_cache", "rootfs"})
    fs::create_directories(g_sandbox + "/" + d);
  fs::create_directories(g_sandbox + "/sdcard/Android/data/" + pkg + "/files");
  fs::create_directories(g_sandbox + "/sdcard/Android/data/" + pkg + "/cache");
  fs::create_directories(g_sandbox + "/sdcard/Android/obb/" + pkg);
  // The game expects its master database where the asset downloader would put it;
  // seed it from the copy shipped inside the APK.
  std::string db_dir = g_sandbox + "/data/files/assets/sqlite/current/en";
  fs::create_directories(db_dir);
  fs::create_directories(g_sandbox + "/data/files/backup");
  std::error_code ec;
  if (!fs::exists(db_dir + "/database.db") && fs::exists(g_assets + "/database.db")) {
    fs::copy_file(g_assets + "/database.db", db_dir + "/database.db", ec);
    rt::log("[vfs] seeded database.db from the APK assets%s", ec ? " (FAILED)" : "");
  }
  rt::log("[vfs] sandbox=%s", g_sandbox.c_str());
  rt::log("[vfs] assets=%s", g_assets.c_str());
}

const std::string& assets_dir() { return g_assets; }

std::string host_path(const char* p) {
  std::string s = p ? p : "";
  std::string pkg = PACKAGE;
  for (const std::string& pre : {"/data/data/" + pkg, "/data/user/0/" + pkg})
    if (has_prefix(s, pre)) return g_sandbox + "/data" + s.substr(pre.size());
  for (const std::string& pre : {std::string("/sdcard"), std::string("/storage/emulated/0"), std::string("/mnt/sdcard")})
    if (has_prefix(s, pre)) return g_sandbox + "/sdcard" + s.substr(pre.size());
  if (has_prefix(s, "assets")) return g_assets + s.substr(6);
  if (!s.empty() && s[0] == '/') return g_sandbox + "/rootfs" + s;
  return g_sandbox + "/" + s;
}

std::string asset_path(const char* name) {
  std::string s = name ? name : "";
  while (!s.empty() && s[0] == '/') s.erase(0, 1);
  if (has_prefix(s, "assets")) s.erase(0, 7);
  return g_assets + "/" + s;
}

}  // namespace vfs
