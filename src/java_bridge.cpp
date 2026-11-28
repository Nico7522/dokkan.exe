// Answers for the Java methods the native code calls (Cocos2dxHelper etc.).
// Add new ones here when the log shows "[java?] ..." lines.
#include "jni.h"
#include "vfs.h"

static std::string files_dir() { return std::string("/data/data/") + vfs::PACKAGE + "/files"; }

JAVA_METHOD(pkg, "org/cocos2dx/lib/Cocos2dxHelper", "getCocos2dxPackageName", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string(vfs::PACKAGE));
}
JAVA_METHOD(wpath, "org/cocos2dx/lib/Cocos2dxHelper", "getCocos2dxWritablePath", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string(files_dir()));
}
JAVA_METHOD(lang, "org/cocos2dx/lib/Cocos2dxHelper", "getCurrentLanguage", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string("en"));
}
JAVA_METHOD(langcode, "org/cocos2dx/lib/Cocos2dxHelper", "getCurrentLanguageCode", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string("en"));
}
JAVA_METHOD(model, "org/cocos2dx/lib/Cocos2dxHelper", "getDeviceModel", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string("Pixel 7"));
}
JAVA_METHOD(version, "org/cocos2dx/lib/Cocos2dxHelper", "getVersion", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string("6.7.0"));
}
JAVA_METHOD(dpi, "org/cocos2dx/lib/Cocos2dxHelper", "getDPI", "()I") { return jni::ret_int(420); }
JAVA_METHOD(sdk, "org/cocos2dx/lib/Cocos2dxHelper", "getSDKVersion", "()I") { return jni::ret_int(33); }
JAVA_METHOD(apk, "org/cocos2dx/lib/Cocos2dxHelper", "getAssetsPath", "()Ljava/lang/String;") {
  return jni::ret_obj(jni::new_string(std::string("/data/app/") + vfs::PACKAGE + "/base.apk"));
}
JAVA_METHOD(glattrs, "org/cocos2dx/lib/Cocos2dxActivity", "getGLContextAttrs", "()[I") {
  return jni::ret_obj(0);
}
