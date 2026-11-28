// Maps Android paths to folders on the Windows side.
#pragma once
#include <string>

namespace vfs {
extern const char* const PACKAGE;
void init(const std::string& sandbox, const std::string& assets);
std::string host_path(const char* guest_path);   // /data/data/<pkg>/... -> sandbox/data/...
std::string asset_path(const char* asset_name);  // APK assets/ entry -> extracted folder
const std::string& assets_dir();
}  // namespace vfs
