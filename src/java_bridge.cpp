// Answers for the Java methods the native code calls (Cocos2dxHelper etc.).
// Add new ones here when the log shows "[java?] ..." lines.
#include <fstream>
#include <map>
#include <sstream>

#include "jni.h"
#include "vfs.h"

namespace {
u64 g_activity = 0, g_assets = 0;

std::string data_dir() { return std::string("/data/data/") + vfs::PACKAGE; }

// ---- SharedPreferences (Cocos2dxHelper.get/set*ForKey), persisted in the sandbox ----
std::map<std::string, std::string>& prefs() {
  static std::map<std::string, std::string> p = [] {
    std::map<std::string, std::string> m;
    std::ifstream f(vfs::host_path((data_dir() + "/shared_prefs/Cocos2dxPrefsFile.tsv").c_str()));
    std::string line;
    while (std::getline(f, line)) {
      size_t t = line.find('\t');
      if (t != std::string::npos) m[line.substr(0, t)] = line.substr(t + 1);
    }
    return m;
  }();
  return p;
}
void save_prefs() {
  std::ofstream f(vfs::host_path((data_dir() + "/shared_prefs/Cocos2dxPrefsFile.tsv").c_str()), std::ios::trunc);
  for (auto& [k, v] : prefs()) f << k << '\t' << v << '\n';
}
bool pref(const std::string& k, std::string& out) {
  auto it = prefs().find(k);
  if (it == prefs().end()) return false;
  out = it->second;
  return true;
}
void set_pref(const std::string& k, const std::string& v) {
  prefs()[k] = v;
  save_prefs();
}
}  // namespace

namespace bridge {
void set_activity(u64 activity, u64 asset_manager) {
  g_activity = activity;
  g_assets = asset_manager;
}
}  // namespace bridge

#define HELPER "org/cocos2dx/lib/Cocos2dxHelper"

JAVA_METHOD(pkg, HELPER, "getCocos2dxPackageName", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string(vfs::PACKAGE)); }
JAVA_METHOD(wpath, HELPER, "getCocos2dxWritablePath", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string(data_dir() + "/files")); }
JAVA_METHOD(cpath, HELPER, "getCocos2dxCachePath", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string(data_dir() + "/cache")); }
JAVA_METHOD(lang, HELPER, "getCurrentLanguage", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("en")); }
JAVA_METHOD(langcode, HELPER, "getCurrentLanguageCode", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("en")); }
JAVA_METHOD(model, HELPER, "getDeviceModel", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("Pixel 7")); }
JAVA_METHOD(version, HELPER, "getVersion", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("6.7.0")); }
JAVA_METHOD(dpi, HELPER, "getDPI", "()I") { return jni::ret_int(420); }
JAVA_METHOD(sdk, HELPER, "getSDKVersion", "()I") { return jni::ret_int(33); }
JAVA_METHOD(apk, HELPER, "getAssetsPath", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string(std::string("/data/app/") + vfs::PACKAGE + "/base.apk"));
}

JAVA_METHOD(gstr, HELPER, "getStringForKey", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;") {
  std::string v;
  return jni::ret_obj(pref(j.str(0), v) ? jni::new_string(v) : j.o(1));
}
JAVA_METHOD(gint, HELPER, "getIntegerForKey", "(Ljava/lang/String;I)I") {
  std::string v;
  return jni::ret_int(pref(j.str(0), v) ? std::stoll(v) : j.i(1));
}
JAVA_METHOD(gbool, HELPER, "getBoolForKey", "(Ljava/lang/String;Z)Z") {
  std::string v;
  return jni::ret_int(pref(j.str(0), v) ? (v == "1") : j.i(1));
}
JAVA_METHOD(gfloat, HELPER, "getFloatForKey", "(Ljava/lang/String;F)F") {
  std::string v;
  return jni::ret_float(pref(j.str(0), v) ? std::stod(v) : j.d(1));
}
JAVA_METHOD(gdouble, HELPER, "getDoubleForKey", "(Ljava/lang/String;D)D") {
  std::string v;
  return jni::ret_float(pref(j.str(0), v) ? std::stod(v) : j.d(1));
}
JAVA_METHOD(sstr, HELPER, "setStringForKey", "(Ljava/lang/String;Ljava/lang/String;)V") { set_pref(j.str(0), j.str(1)); return {}; }
JAVA_METHOD(sint, HELPER, "setIntegerForKey", "(Ljava/lang/String;I)V") { set_pref(j.str(0), std::to_string(j.i(1))); return {}; }
JAVA_METHOD(sbool, HELPER, "setBoolForKey", "(Ljava/lang/String;Z)V") { set_pref(j.str(0), j.i(1) ? "1" : "0"); return {}; }
JAVA_METHOD(sfloat, HELPER, "setFloatForKey", "(Ljava/lang/String;F)V") { set_pref(j.str(0), std::to_string(j.d(1))); return {}; }
JAVA_METHOD(sdouble, HELPER, "setDoubleForKey", "(Ljava/lang/String;D)V") { set_pref(j.str(0), std::to_string(j.d(1))); return {}; }
JAVA_METHOD(delkey, HELPER, "deleteValueForKey", "(Ljava/lang/String;)V") {
  prefs().erase(j.str(0));
  save_prefs();
  return {};
}

// ---- activity / context ----
JAVA_METHOD(getctx, "org/cocos2dx/lib/Cocos2dxActivity", "getContext", "()Landroid/content/Context;") { return jni::ret_obj(g_activity); }
JAVA_METHOD(getassets, "*", "getAssets", "()Landroid/content/res/AssetManager;") { return jni::ret_obj(g_assets); }
JAVA_METHOD(glattrs, "org/cocos2dx/lib/Cocos2dxActivity", "getGLContextAttrs", "()[I") { return jni::ret_obj(0); }
JAVA_METHOD(anim, "org/cocos2dx/lib/Cocos2dxRenderer", "setAnimationInterval", "(F)V") { return {}; }

// Class loading: JniHelper keeps the activity's ClassLoader and calls loadClass("a.b.C").
JAVA_METHOD(getcl, "*", "getClassLoader", "()Ljava/lang/ClassLoader;") {
  return jni::ret_obj(jni::new_object("java/lang/ClassLoader"));
}
JAVA_METHOD(loadclass, "java/lang/ClassLoader", "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") {
  std::string n = j.str(0);
  for (char& ch : n)
    if (ch == '.') ch = '/';
  return jni::ret_obj(jni::find_class(n));
}

// ---- Aktsk (developer) extensions ----
JAVA_METHOD(country, "jp/aktsk/cocos2dx/extension/DeviceInfo", "getCountryCode", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("US")); }
JAVA_METHOD(notifok, "jp/aktsk/cocos2dx/extension/Permission", "isNotificationPermissionConfirmed", "()Z") { return jni::ret_int(1); }
JAVA_METHOD(notifreq, "jp/aktsk/cocos2dx/extension/Permission", "requestNotificationPermission", "()V") { return {}; }
JAVA_METHOD(appver, "jp/aktsk/cocos2dx/extension/DeviceInfo", "getAppVersionName", "()Ljava/lang/String;") { return jni::ret_obj(jni::new_string("6.7.0")); }
JAVA_METHOD(hasid, "jp/aktsk/cocos2dx/extension/Identifier", "hasIdentifier", "(Ljava/lang/String;)Z") { return jni::ret_int(0); }
