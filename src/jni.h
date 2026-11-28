// A fake Java VM: JNIEnv / JavaVM function tables backed by host code.
// Java methods called from native code are answered by handlers registered
// with JAVA_METHOD (see java_bridge.cpp); unknown ones are logged and return 0/null.
#pragma once
#include <string>
#include <vector>

#include "runtime.h"

namespace jni {

struct JCall {
  std::string cls, name, sig;
  u64 self = 0;
  std::vector<u64> a;       // integer / reference arguments (sign-extended)
  std::vector<double> fa;   // floating point arguments
  i64 i(size_t n) const { return (i64)a[n]; }
  u64 o(size_t n) const { return a[n]; }
  double d(size_t n) const { return fa[n]; }
  std::string str(size_t n) const;
};
struct JRet {
  u64 v = 0;
  double d = 0;
};
using JFn = JRet (*)(JCall&);
struct JReg { JReg(const char* cls, const char* name, const char* sig, JFn fn); };

#define JAVA_METHOD(id, cls, name, sig)                     \
  static jni::JRet id##_jimpl(jni::JCall& j);               \
  static jni::JReg id##_jreg(cls, name, sig, id##_jimpl);   \
  static jni::JRet id##_jimpl([[maybe_unused]] jni::JCall& j)

void init();
u64 vm();
u64 env();
u64 new_string(const std::string& s);
std::string get_string(u64 h);
u64 new_object(const std::string& cls);
u64 find_class(const std::string& name);
u64 new_byte_array(const void* data, u64 len);
u64 new_int_array(const i32* data, u64 count);
u64 new_float_array(const float* data, u64 count);
u64 new_object_array(const std::string& elem_cls, const std::vector<u64>& elems);
std::string class_of(u64 h);
u64 registered_native(const std::string& cls, const std::string& name);
inline JRet ret_obj(u64 o) { return JRet{o, 0}; }
inline JRet ret_int(i64 v) { return JRet{(u64)v, 0}; }
inline JRet ret_float(double v) { return JRet{0, v}; }

}  // namespace jni

namespace bridge {
void set_activity(u64 activity, u64 asset_manager);
}
