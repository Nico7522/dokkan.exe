// Maps Android paths to folders on the Windows side.
//
// /data/data/<pkg>/files can be backed by a read-only copy of a real device's
// files folder (--files). Reads see that copy; writes go to the sandbox
// (copy-on-write), so the original data is never modified.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace vfs {
extern const char* const PACKAGE;
void init(const std::string& sandbox, const std::string& assets, const std::string& files);
std::string host_path(const char* guest_path);  // for reading / stat
// For writing: always in the sandbox. With copy_existing, a file that only exists
// in the read-only layer is copied up first (open for update / append).
std::string host_path_write(const char* guest_path, bool copy_existing);
// Directory listing merged across both layers: (name, is_dir).
std::vector<std::pair<std::string, bool>> list_dir(const char* guest_path, bool& exists);
std::string asset_path(const char* asset_name);  // APK assets/ entry -> extracted folder
const std::string& assets_dir();
}  // namespace vfs
