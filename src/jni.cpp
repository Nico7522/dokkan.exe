#include "jni.h"

#include <algorithm>
#include <deque>
#include <unordered_map>

#include "gformat.h"
#include "heap.h"

using rt::ptr;
using rt::rd;
using rt::wr;

namespace jni {
namespace {

enum Kind { K_OBJ, K_CLASS, K_STRING, K_PARRAY, K_OARRAY };
struct Obj {
  Kind k = K_OBJ;
  std::string cls;
  std::string str;
  u64 data = 0, len = 0;
  int esz = 0;
  std::vector<u64> elems;
};
std::deque<Obj> g_objs(1);  // handle 0 = null
constexpr u64 OBJ_BASE = 0x6A0000000000ull, MID_BASE = 0x6D0000000000ull, FID_BASE = 0x6F0000000000ull;
std::unordered_map<std::string, u64> g_classes;

struct Member {
  std::string cls, name, sig;
};
std::vector<Member> g_methods, g_fields;
std::unordered_map<std::string, u64> g_member_idx;
std::unordered_map<std::string, u64> g_natives;
std::unordered_map<std::string, int> g_unknown;
u64 g_vm = 0, g_env = 0;

std::unordered_map<std::string, JFn>& registry() {
  static std::unordered_map<std::string, JFn> m;
  return m;
}

Obj* get(u64 h) {
  if (h < OBJ_BASE) return nullptr;
  u64 i = (h - OBJ_BASE) / 16;
  return i < g_objs.size() ? &g_objs[i] : nullptr;
}
u64 add(Obj o) {
  g_objs.push_back(std::move(o));
  return OBJ_BASE + (g_objs.size() - 1) * 16;
}

u64 member_id(std::vector<Member>& v, u64 base, const std::string& cls, const std::string& name, const std::string& sig) {
  std::string key = (base == MID_BASE ? "m:" : "f:") + cls + "." + name + sig;
  auto it = g_member_idx.find(key);
  if (it != g_member_idx.end()) return base + it->second * 16;
  v.push_back({cls, name, sig});
  g_member_idx[key] = v.size() - 1;
  return base + (v.size() - 1) * 16;
}
const Member& member(std::vector<Member>& v, u64 base, u64 id) {
  static Member none{"?", "?", "()V"};
  u64 i = (id - base) / 16;
  return id >= base && i < v.size() ? v[i] : none;
}

const char* TYPES[10] = {"Object", "Boolean", "Byte", "Char", "Short", "Int", "Long", "Float", "Double", "Void"};
const char TYPE_CH[10] = {'L', 'Z', 'B', 'C', 'S', 'I', 'J', 'F', 'D', 'V'};
const int PRIM_SIZE[10] = {8, 1, 1, 2, 2, 4, 8, 4, 8, 0};

std::vector<std::string> env_names() {
  std::vector<std::string> n(233);
  const char* fixed0[] = {"reserved0", "reserved1", "reserved2", "reserved3", "GetVersion", "DefineClass", "FindClass",
                          "FromReflectedMethod", "FromReflectedField", "ToReflectedMethod", "GetSuperclass",
                          "IsAssignableFrom", "ToReflectedField", "Throw", "ThrowNew", "ExceptionOccurred",
                          "ExceptionDescribe", "ExceptionClear", "FatalError", "PushLocalFrame", "PopLocalFrame",
                          "NewGlobalRef", "DeleteGlobalRef", "DeleteLocalRef", "IsSameObject", "NewLocalRef",
                          "EnsureLocalCapacity", "AllocObject", "NewObject", "NewObjectV", "NewObjectA",
                          "GetObjectClass", "IsInstanceOf", "GetMethodID"};
  for (int i = 0; i < 34; i++) n[i] = fixed0[i];
  const char* var[3] = {"", "V", "A"};
  for (int t = 0; t < 10; t++)
    for (int v = 0; v < 3; v++) {
      n[34 + t * 3 + v] = std::string("Call") + TYPES[t] + "Method" + var[v];
      n[64 + t * 3 + v] = std::string("CallNonvirtual") + TYPES[t] + "Method" + var[v];
      n[114 + t * 3 + v] = std::string("CallStatic") + TYPES[t] + "Method" + var[v];
    }
  n[94] = "GetFieldID";
  n[113] = "GetStaticMethodID";
  n[144] = "GetStaticFieldID";
  for (int t = 0; t < 9; t++) {
    n[95 + t] = std::string("Get") + TYPES[t] + "Field";
    n[104 + t] = std::string("Set") + TYPES[t] + "Field";
    n[145 + t] = std::string("GetStatic") + TYPES[t] + "Field";
    n[154 + t] = std::string("SetStatic") + TYPES[t] + "Field";
  }
  const char* fixed163[] = {"NewString", "GetStringLength", "GetStringChars", "ReleaseStringChars", "NewStringUTF",
                            "GetStringUTFLength", "GetStringUTFChars", "ReleaseStringUTFChars", "GetArrayLength",
                            "NewObjectArray", "GetObjectArrayElement", "SetObjectArrayElement"};
  for (int i = 0; i < 12; i++) n[163 + i] = fixed163[i];
  for (int t = 1; t <= 8; t++) {
    n[175 + t - 1] = std::string("New") + TYPES[t] + "Array";
    n[183 + t - 1] = std::string("Get") + TYPES[t] + "ArrayElements";
    n[191 + t - 1] = std::string("Release") + TYPES[t] + "ArrayElements";
    n[199 + t - 1] = std::string("Get") + TYPES[t] + "ArrayRegion";
    n[207 + t - 1] = std::string("Set") + TYPES[t] + "ArrayRegion";
  }
  const char* fixed215[] = {"RegisterNatives", "UnregisterNatives", "MonitorEnter", "MonitorExit", "GetJavaVM",
                            "GetStringRegion", "GetStringUTFRegion", "GetPrimitiveArrayCritical",
                            "ReleasePrimitiveArrayCritical", "GetStringCritical", "ReleaseStringCritical",
                            "NewWeakGlobalRef", "DeleteWeakGlobalRef", "ExceptionCheck", "NewDirectByteBuffer",
                            "GetDirectBufferAddress", "GetDirectBufferCapacity", "GetObjectRefType"};
  for (int i = 0; i < 18; i++) n[215 + i] = fixed215[i];
  return n;
}
std::vector<std::string> g_env_names;

std::vector<char> param_kinds(const std::string& sig) {
  std::vector<char> out;
  size_t i = 1;
  while (i < sig.size() && sig[i] != ')') {
    char ch = sig[i];
    if (ch == 'L') { out.push_back('L'); i = sig.find(';', i) + 1; }
    else if (ch == '[') {
      while (i < sig.size() && sig[i] == '[') i++;
      if (i < sig.size() && sig[i] == 'L') i = sig.find(';', i) + 1; else i++;
      out.push_back('L');
    } else { out.push_back(ch); i++; }
  }
  return out;
}

u64 extend(char k, u64 v) {
  switch (k) {
    case 'Z': return (u8)v;
    case 'B': return (u64)(i64)(i8)v;
    case 'C': return (u16)v;
    case 'S': return (u64)(i64)(i16)v;
    case 'I': return (u64)(i64)(i32)v;
    default: return v;
  }
}

// variant 0 = C varargs, 1 = va_list, 2 = jvalue array
void collect_args(JCall& j, const rt::Ctx& c, int var, int argi) {
  auto kinds = param_kinds(j.sig);
  if (var == 2) {
    u64 p = c.x(argi);
    for (char k : kinds) {
      if (k == 'F') { j.fa.push_back(rd<float>(p)); j.a.push_back(0); }
      else if (k == 'D') { j.fa.push_back(rd<double>(p)); j.a.push_back(0); }
      else { j.a.push_back(extend(k, rd<u64>(p))); j.fa.push_back(0); }
      p += 8;
    }
    return;
  }
  RegArgs ra(c, argi);
  VaArgs* va = nullptr;
  VaArgs vstore(var == 1 ? c.x(argi) : rt::DATA_BASE);
  if (var == 1) va = &vstore;
  ArgSrc& src = va ? static_cast<ArgSrc&>(*va) : static_cast<ArgSrc&>(ra);
  for (char k : kinds) {
    if (k == 'F' || k == 'D') { j.fa.push_back(src.fp()); j.a.push_back(0); }
    else { j.a.push_back(extend(k, src.gp())); j.fa.push_back(0); }
  }
}

JRet invoke(JCall& j, bool is_static) {
  auto& r = registry();
  auto it = r.find(j.cls + "." + j.name + j.sig);
  if (it == r.end()) it = r.find(j.cls + "." + j.name);
  if (it == r.end()) it = r.find("*." + j.name + j.sig);  // any class
  if (it == r.end()) it = r.find("*." + j.name);
  if (it != r.end()) {
    if (rt::trace()) rt::log("[java] %s.%s%s", j.cls.c_str(), j.name.c_str(), j.sig.c_str());
    return it->second(j);
  }
  std::string key = j.cls + "." + j.name + j.sig;
  if (g_unknown[key]++ < 2) {
    std::string args;
    for (size_t i = 0; i < j.a.size(); i++) {
      Obj* o = get(j.a[i]);
      if (o && o->k == K_STRING) args += "\"" + o->str + "\" ";
      else { char b[32]; snprintf(b, sizeof b, "0x%llx ", j.a[i]); args += b; }
    }
    rt::log("[java?] %s%s.%s%s args: %s", is_static ? "static " : "", j.cls.c_str(), j.name.c_str(), j.sig.c_str(), args.c_str());
  }
  return {};
}

void set_result(rt::Ctx& c, int t, const JRet& r) {
  if (t == 7) c.retf((float)r.d);
  else if (t == 8) c.retd(r.d);
  else if (t != 9) c.ret(extend(TYPE_CH[t], r.v));
}

std::string class_name_of(u64 h) {
  Obj* o = get(h);
  if (!o) return "?";
  return o->k == K_CLASS ? o->str : o->cls;
}

u64 new_prim_array(int t, u64 len) {
  Obj o;
  o.k = K_PARRAY;
  o.cls = std::string("[") + TYPE_CH[t];
  o.esz = PRIM_SIZE[t];
  o.len = len;
  o.data = heap::alloc(len * o.esz + 8);
  std::memset(ptr(o.data), 0, len * o.esz + 8);
  return add(std::move(o));
}

void env_dispatch(rt::Ctx& c) {
  int idx = (int)c.user;
  // Call*Method families
  if ((idx >= 34 && idx <= 93) || (idx >= 114 && idx <= 143) || (idx >= 28 && idx <= 30)) {
    bool stat = idx >= 114, nonvirt = idx >= 64 && idx <= 93, ctor = idx <= 30;
    int base = ctor ? 28 : stat ? 114 : nonvirt ? 64 : 34;
    int t = ctor ? 0 : (idx - base) / 3, var = (idx - base) % 3;
    int mid_arg = nonvirt ? 3 : 2;
    const Member& m = member(g_methods, MID_BASE, c.x(mid_arg));
    JCall j;
    j.cls = m.cls;
    j.name = m.name;
    j.sig = m.sig;
    if (ctor) j.self = new_object(class_name_of(c.x(1)));
    else if (!stat) j.self = c.x(1);
    collect_args(j, c, var, mid_arg + 1);
    JRet r = invoke(j, stat);
    if (ctor) c.ret(r.v ? r.v : j.self);
    else set_result(c, t, r);
    return;
  }
  // Get/Set fields: logged, read as zero
  if ((idx >= 95 && idx <= 112) || (idx >= 145 && idx <= 162)) {
    bool stat = idx >= 145;
    int rel = idx - (stat ? 145 : 95);
    bool set = rel >= 9;
    int t = rel % 9;
    const Member& f = member(g_fields, FID_BASE, c.x(2));
    std::string key = std::string(set ? "set " : "get ") + f.cls + "." + f.name;
    if (g_unknown[key]++ < 2) rt::log("[java?] field %s %s", key.c_str(), f.sig.c_str());
    if (!set) set_result(c, t, {});
    return;
  }
  if (idx >= 175 && idx <= 182) { c.ret(new_prim_array(idx - 175 + 1, c.x(1))); return; }
  if (idx >= 183 && idx <= 190) {  // Get<P>ArrayElements
    Obj* o = get(c.x(1));
    if (c.x(2)) wr<u8>(c.x(2), 0);
    c.ret(o ? o->data : 0);
    return;
  }
  if (idx >= 191 && idx <= 198) return;  // Release<P>ArrayElements
  if (idx >= 199 && idx <= 214) {        // Get/Set<P>ArrayRegion(env, arr, start, len, buf)
    Obj* o = get(c.x(1));
    if (!o) return;
    u64 off = c.x(2) * o->esz, n = c.x(3) * o->esz;
    if (idx <= 206) std::memcpy(ptr(c.x(4)), ptr(o->data + off), n);
    else std::memcpy(ptr(o->data + off), ptr(c.x(4)), n);
    return;
  }
  switch (idx) {
    case 4: c.ret(0x10006); return;  // GetVersion
    case 6: c.ret(find_class(c.s(1))); return;
    case 10: c.ret(0); return;                                 // GetSuperclass
    case 11: c.ret(1); return;                                 // IsAssignableFrom
    case 13: case 14:                                          // Throw / ThrowNew
      rt::log("[java] native code threw %s %s", class_name_of(c.x(1)).c_str(), idx == 14 ? c.s(2) : "");
      c.ret(0);
      return;
    case 15: c.ret(0); return;  // ExceptionOccurred
    case 16: case 17: return;   // ExceptionDescribe / Clear
    case 18: rt::fatal("JNI FatalError: %s", c.s(1));
    case 19: c.ret(0); return;          // PushLocalFrame
    case 20: c.ret(c.x(1)); return;     // PopLocalFrame
    case 21: case 25: case 226: c.ret(c.x(1)); return;  // New{Global,Local,WeakGlobal}Ref
    case 22: case 23: case 227: return;                 // Delete*Ref
    case 24: c.ret(c.x(1) == c.x(2)); return;           // IsSameObject
    case 26: c.ret(0); return;                          // EnsureLocalCapacity
    case 27: c.ret(new_object(class_name_of(c.x(1)))); return;  // AllocObject
    case 31: c.ret(find_class(class_name_of(c.x(1)))); return;  // GetObjectClass
    case 32: c.ret(1); return;                                  // IsInstanceOf
    case 33: case 113:                                          // Get(Static)MethodID
      c.ret(member_id(g_methods, MID_BASE, class_name_of(c.x(1)), c.s(2), c.s(3)));
      return;
    case 94: case 144:  // Get(Static)FieldID
      c.ret(member_id(g_fields, FID_BASE, class_name_of(c.x(1)), c.s(2), c.s(3)));
      return;
    case 163: {  // NewString(env, jchar*, len)
      std::string s;
      for (u64 i = 0; i < c.x(2); i++) append_utf8(s, rd<u16>(c.x(1) + 2 * i));
      c.ret(new_string(s));
      return;
    }
    case 164: case 168: {  // GetStringLength / GetStringUTFLength
      Obj* o = get(c.x(1));
      c.ret(o ? o->str.size() : 0);
      return;
    }
    case 165: case 224: {  // GetStringChars / GetStringCritical -> UTF-16 copy (ASCII-safe)
      Obj* o = get(c.x(1));
      std::string s = o ? o->str : "";
      u64 p = heap::alloc(2 * s.size() + 2);
      for (size_t i = 0; i < s.size(); i++) wr<u16>(p + 2 * i, (u8)s[i]);
      wr<u16>(p + 2 * s.size(), 0);
      if (c.x(2)) wr<u8>(c.x(2), 1);
      c.ret(p);
      return;
    }
    case 166: case 170: case 225: heap::release(c.x(2)); return;  // Release string chars
    case 167: c.ret(c.x(1) ? new_string(c.s(1)) : 0); return;     // NewStringUTF
    case 169: {                                                    // GetStringUTFChars
      Obj* o = get(c.x(1));
      std::string s = o ? o->str : "";
      u64 p = heap::alloc(s.size() + 1);
      std::memcpy(ptr(p), s.c_str(), s.size() + 1);
      if (c.x(2)) wr<u8>(c.x(2), 1);
      c.ret(p);
      return;
    }
    case 171: {  // GetArrayLength
      Obj* o = get(c.x(1));
      c.ret(!o ? 0 : o->k == K_OARRAY ? o->elems.size() : o->len);
      return;
    }
    case 172: {  // NewObjectArray(env, len, cls, init)
      Obj o;
      o.k = K_OARRAY;
      o.cls = "[L" + class_name_of(c.x(2)) + ";";
      o.elems.assign(c.x(1), c.x(3));
      c.ret(add(std::move(o)));
      return;
    }
    case 173: {
      Obj* o = get(c.x(1));
      c.ret(o && o->k == K_OARRAY && c.x(2) < o->elems.size() ? o->elems[c.x(2)] : 0);
      return;
    }
    case 174: {
      Obj* o = get(c.x(1));
      if (o && o->k == K_OARRAY && c.x(2) < o->elems.size()) o->elems[c.x(2)] = c.x(3);
      return;
    }
    case 215: {  // RegisterNatives(env, clazz, JNINativeMethod*, n)
      std::string cls = class_name_of(c.x(1));
      for (u64 i = 0; i < c.x(3); i++) {
        u64 m = c.x(2) + 24 * i;
        std::string name = ptr<char>(rd<u64>(m)), sig = ptr<char>(rd<u64>(m + 8));
        g_natives[cls + "." + name] = rd<u64>(m + 16);
        rt::log("[jni] RegisterNatives %s.%s%s -> %s", cls.c_str(), name.c_str(), sig.c_str(), rt::sym(rd<u64>(m + 16)).c_str());
      }
      c.ret(0);
      return;
    }
    case 216: c.ret(0); return;
    case 217: case 218: c.ret(0); return;  // Monitor*
    case 219: wr<u64>(c.x(1), g_vm); c.ret(0); return;
    case 220: {  // GetStringRegion(env, str, start, len, jchar* buf)
      Obj* o = get(c.x(1));
      for (u64 i = 0; i < c.x(3); i++)
        wr<u16>(c.x(4) + 2 * i, o && c.x(2) + i < o->str.size() ? (u8)o->str[c.x(2) + i] : 0);
      return;
    }
    case 221: {  // GetStringUTFRegion
      Obj* o = get(c.x(1));
      std::string s = o ? o->str.substr(std::min<u64>(c.x(2), o->str.size()), c.x(3)) : "";
      std::memcpy(ptr(c.x(4)), s.c_str(), s.size() + 1);
      return;
    }
    case 222: { Obj* o = get(c.x(1)); c.ret(o ? o->data : 0); return; }  // GetPrimitiveArrayCritical
    case 223: return;
    case 228: c.ret(0); return;  // ExceptionCheck
    case 229: c.ret(0); return;  // NewDirectByteBuffer
    case 230: c.ret(0); return;
    case 231: c.reti(-1); return;
    case 232: c.ret(1); return;  // GetObjectRefType: local
    default:
      if (g_unknown[g_env_names[idx]]++ < 3) rt::log("[jni] JNIEnv::%s not implemented", g_env_names[idx].c_str());
      c.ret(0);
  }
}

void vm_dispatch(rt::Ctx& c) {
  switch (c.user) {
    case 3: c.ret(0); return;                                       // DestroyJavaVM
    case 4: case 6: case 7: wr<u64>(c.x(1), g_env); c.ret(0); return;  // Attach / GetEnv / AttachAsDaemon
    case 5: c.ret(0); return;                                       // DetachCurrentThread
    default: c.ret(0);
  }
}

}  // namespace

std::string JCall::str(size_t n) const { return get_string(a[n]); }

JReg::JReg(const char* cls, const char* name, const char* sig, JFn fn) {
  registry()[std::string(cls) + "." + name + (sig ? sig : "")] = fn;
}

void init() {
  g_env_names = env_names();
  u64 env_table = rt::data_alloc(8 * 233);
  for (int i = 4; i < 233; i++)
    wr<u64>(env_table + 8ull * i, rt::stub_with("JNIEnv::" + g_env_names[i], env_dispatch, (u64)i));
  g_env = rt::data_alloc(16);
  wr<u64>(g_env, env_table);

  const char* vm_names[8] = {"r0", "r1", "r2", "DestroyJavaVM", "AttachCurrentThread", "DetachCurrentThread",
                             "GetEnv", "AttachCurrentThreadAsDaemon"};
  u64 vm_table = rt::data_alloc(8 * 8);
  for (int i = 3; i < 8; i++) wr<u64>(vm_table + 8ull * i, rt::stub_with(std::string("JavaVM::") + vm_names[i], vm_dispatch, (u64)i));
  g_vm = rt::data_alloc(16);
  wr<u64>(g_vm, vm_table);
}

u64 vm() { return g_vm; }
u64 env() { return g_env; }

u64 new_string(const std::string& s) {
  Obj o;
  o.k = K_STRING;
  o.cls = "java/lang/String";
  o.str = s;
  return add(std::move(o));
}

std::string get_string(u64 h) {
  Obj* o = get(h);
  return o && o->k == K_STRING ? o->str : std::string();
}

u64 new_object(const std::string& cls) {
  Obj o;
  o.cls = cls;
  return add(std::move(o));
}

u64 find_class(const std::string& name) {
  auto it = g_classes.find(name);
  if (it != g_classes.end()) return it->second;
  Obj o;
  o.k = K_CLASS;
  o.cls = "java/lang/Class";
  o.str = name;
  u64 h = add(std::move(o));
  g_classes[name] = h;
  return h;
}

u64 new_byte_array(const void* data, u64 len) {
  u64 h = new_prim_array(2, len);
  std::memcpy(ptr(get(h)->data), data, len);
  return h;
}

u64 new_int_array(const i32* data, u64 count) {
  u64 h = new_prim_array(5, count);
  std::memcpy(ptr(get(h)->data), data, count * 4);
  return h;
}

u64 new_float_array(const float* data, u64 count) {
  u64 h = new_prim_array(7, count);
  std::memcpy(ptr(get(h)->data), data, count * 4);
  return h;
}

u64 new_object_array(const std::string& elem_cls, const std::vector<u64>& elems) {
  Obj o;
  o.k = K_OARRAY;
  o.cls = "[L" + elem_cls + ";";
  o.elems = elems;
  return add(std::move(o));
}

std::string class_of(u64 h) { return class_name_of(h); }

u64 registered_native(const std::string& cls, const std::string& name) {
  auto it = g_natives.find(cls + "." + name);
  return it == g_natives.end() ? 0 : it->second;
}

}  // namespace jni
