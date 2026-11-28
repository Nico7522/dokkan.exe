#include "vfs.h"

#include <filesystem>
#include <set>

#include "runtime.h"

namespace fs = std::filesystem;

namespace vfs {

const char* const PACKAGE = "com.bandainamcogames.dbzdokkanww";

namespace {
std::string g_sandbox, g_assets, g_files;  // g_files: read-only device copy (may be empty)

bool has_prefix(const std::string& s, const std::string& pre) {
  return s.compare(0, pre.size(), pre) == 0 && (s.size() == pre.size() || s[pre.size()] == '/');
}

// Sandbox path, plus the read-only path when the file lives under <pkg>/files.
std::string resolve(const char* p, std::string* lower) {
  std::string s = p ? p : "";
  std::string pkg = PACKAGE;
  for (const std::string& pre : {"/data/data/" + pkg, "/data/user/0/" + pkg}) {
    if (!has_prefix(s, pre)) continue;
    std::string rest = s.substr(pre.size());
    if (lower && !g_files.empty() && has_prefix(rest, "/files")) *lower = g_files + rest.substr(6);
    return g_sandbox + "/data" + rest;
  }
  for (const std::string& pre : {std::string("/sdcard"), std::string("/storage/emulated/0"), std::string("/mnt/sdcard")})
    if (has_prefix(s, pre)) return g_sandbox + "/sdcard" + s.substr(pre.size());
  if (has_prefix(s, "assets")) return g_assets + s.substr(6);
  if (!s.empty() && s[0] == '/') return g_sandbox + "/rootfs" + s;
  return g_sandbox + "/" + s;
}
}  // namespace

void init(const std::string& sandbox, const std::string& assets, const std::string& files) {
  g_sandbox = fs::absolute(sandbox).generic_string();
  g_assets = fs::absolute(assets).generic_string();
  if (!fs::is_directory(g_assets)) rt::fatal("assets folder not found: %s", g_assets.c_str());
  if (!files.empty() && fs::is_directory(files)) g_files = fs::absolute(files).generic_string();
  std::string pkg = PACKAGE;
  for (const char* d : {"data/files", "data/cache", "data/databases", "data/shared_prefs", "data/code_cache", "rootfs"})
    fs::create_directories(g_sandbox + "/" + d);
  fs::create_directories(g_sandbox + "/sdcard/Android/data/" + pkg + "/files");
  fs::create_directories(g_sandbox + "/sdcard/Android/data/" + pkg + "/cache");
  fs::create_directories(g_sandbox + "/sdcard/Android/obb/" + pkg);

  std::string db_dir = g_sandbox + "/data/files/assets/sqlite/current/en";
  std::error_code ec;
  if (!g_files.empty()) {
    // An earlier run may have seeded the small APK database: it would hide the real one.
    if (fs::exists(db_dir + "/database.db") && fs::file_size(db_dir + "/database.db", ec) == fs::file_size(g_assets + "/database.db", ec)) {
      fs::remove(db_dir + "/database.db", ec);
      rt::log("[vfs] removed the APK database seeded by an earlier run");
    }
    rt::log("[vfs] device files (read-only)=%s", g_files.c_str());
  } else {
    // No device data: seed the master database from the copy shipped inside the APK.
    fs::create_directories(db_dir);
    fs::create_directories(g_sandbox + "/data/files/backup");
    if (!fs::exists(db_dir + "/database.db") && fs::exists(g_assets + "/database.db")) {
      fs::copy_file(g_assets + "/database.db", db_dir + "/database.db", ec);
      rt::log("[vfs] seeded database.db from the APK assets%s", ec ? " (FAILED)" : "");
    }
  }
  rt::log("[vfs] sandbox=%s", g_sandbox.c_str());
  rt::log("[vfs] assets=%s", g_assets.c_str());
}

const std::string& assets_dir() { return g_assets; }

std::string host_path(const char* p) {
  std::string lower;
  std::string upper = resolve(p, &lower);
  std::error_code ec;
  if (!lower.empty() && !fs::exists(upper, ec) && fs::exists(lower, ec)) return lower;
  return upper;
}

std::string host_path_write(const char* p, bool copy_existing) {
  std::string lower;
  std::string upper = resolve(p, &lower);
  if (lower.empty()) return upper;
  std::error_code ec;
  fs::path up(upper);
  if (!fs::exists(up.parent_path(), ec) && fs::is_directory(fs::path(lower).parent_path(), ec))
    fs::create_directories(up.parent_path(), ec);
  if (copy_existing && !fs::exists(up, ec) && fs::is_regular_file(lower, ec)) {
    fs::copy_file(lower, up, ec);
    rt::log("[vfs] copy-on-write: %s%s", p, ec ? " (FAILED)" : "");
  }
  return upper;
}

std::vector<std::pair<std::string, bool>> list_dir(const char* p, bool& exists) {
  std::string lower;
  std::string upper = resolve(p, &lower);
  std::set<std::string> seen;
  std::vector<std::pair<std::string, bool>> out;
  std::error_code ec;
  exists = false;
  for (const std::string& dir : {upper, lower}) {
    if (dir.empty() || !fs::is_directory(dir, ec)) continue;
    exists = true;
    for (auto& e : fs::directory_iterator(dir, ec)) {
      std::string n = e.path().filename().string();
      if (seen.insert(n).second) out.push_back({n, e.is_directory(ec)});
    }
  }
  return out;
}

std::string asset_path(const char* name) {
  std::string s = name ? name : "";
  while (!s.empty() && s[0] == '/') s.erase(0, 1);
  if (has_prefix(s, "assets")) s.erase(0, 7);
  return g_assets + "/" + s;
}

}  // namespace vfs
