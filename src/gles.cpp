// OpenGL ES 2.0 -> desktop OpenGL (3.0 compatibility profile).
// Guest pointers are host pointers, so buffers/pixels/arrays pass straight through.
#include <windows.h>

#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform.h"
#include "runtime.h"

using rt::ptr;
using rt::rd;
using rt::wr;

typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef float GLfloat;
typedef double GLdouble;
typedef char GLchar;
typedef unsigned char GLubyte;
typedef i64 GLsizeiptr;
typedef i64 GLintptr;
#define GLAPI __stdcall

// name, return type, parameter list
#define GL_FUNCS(X)                                                                                           \
  X(glActiveTexture, void, (GLenum))                                                                          \
  X(glAttachShader, void, (GLuint, GLuint))                                                                   \
  X(glBindBuffer, void, (GLenum, GLuint))                                                                     \
  X(glBindFramebuffer, void, (GLenum, GLuint))                                                                \
  X(glBindTexture, void, (GLenum, GLuint))                                                                    \
  X(glBlendEquationSeparate, void, (GLenum, GLenum))                                                          \
  X(glBlendFuncSeparate, void, (GLenum, GLenum, GLenum, GLenum))                                              \
  X(glBufferData, void, (GLenum, GLsizeiptr, const void*, GLenum))                                            \
  X(glBufferSubData, void, (GLenum, GLintptr, GLsizeiptr, const void*))                                       \
  X(glClear, void, (GLbitfield))                                                                              \
  X(glClearColor, void, (GLfloat, GLfloat, GLfloat, GLfloat))                                                 \
  X(glClearDepth, void, (GLdouble))                                                                           \
  X(glClearStencil, void, (GLint))                                                                            \
  X(glColorMask, void, (GLboolean, GLboolean, GLboolean, GLboolean))                                          \
  X(glCompileShader, void, (GLuint))                                                                          \
  X(glCompressedTexImage2D, void, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*))     \
  X(glCompressedTexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void*)) \
  X(glCreateProgram, GLuint, ())                                                                              \
  X(glCreateShader, GLuint, (GLenum))                                                                         \
  X(glCullFace, void, (GLenum))                                                                               \
  X(glDeleteBuffers, void, (GLsizei, const GLuint*))                                                          \
  X(glDeleteFramebuffers, void, (GLsizei, const GLuint*))                                                     \
  X(glDeleteProgram, void, (GLuint))                                                                          \
  X(glDeleteShader, void, (GLuint))                                                                           \
  X(glDeleteTextures, void, (GLsizei, const GLuint*))                                                         \
  X(glDepthFunc, void, (GLenum))                                                                              \
  X(glDepthMask, void, (GLboolean))                                                                           \
  X(glDisable, void, (GLenum))                                                                                \
  X(glDrawArrays, void, (GLenum, GLint, GLsizei))                                                             \
  X(glDrawElements, void, (GLenum, GLsizei, GLenum, const void*))                                             \
  X(glEnable, void, (GLenum))                                                                                 \
  X(glEnableVertexAttribArray, void, (GLuint))                                                                \
  X(glDisableVertexAttribArray, void, (GLuint))                                                               \
  X(glFlush, void, ())                                                                                        \
  X(glFramebufferTexture2D, void, (GLenum, GLenum, GLenum, GLuint, GLint))                                    \
  X(glFrontFace, void, (GLenum))                                                                              \
  X(glGenBuffers, void, (GLsizei, GLuint*))                                                                   \
  X(glGenerateMipmap, void, (GLenum))                                                                         \
  X(glGenFramebuffers, void, (GLsizei, GLuint*))                                                              \
  X(glGenTextures, void, (GLsizei, GLuint*))                                                                  \
  X(glGetActiveAttrib, void, (GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, GLchar*))                   \
  X(glGetActiveUniform, void, (GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, GLchar*))                  \
  X(glGetAttribLocation, GLint, (GLuint, const GLchar*))                                                      \
  X(glGetBooleanv, void, (GLenum, GLboolean*))                                                                \
  X(glGetFloatv, void, (GLenum, GLfloat*))                                                                    \
  X(glGetIntegerv, void, (GLenum, GLint*))                                                                    \
  X(glGetProgramiv, void, (GLuint, GLenum, GLint*))                                                           \
  X(glGetShaderiv, void, (GLuint, GLenum, GLint*))                                                            \
  X(glGetShaderInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                                           \
  X(glGetProgramInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*))                                          \
  X(glGetString, const GLubyte*, (GLenum))                                                                    \
  X(glGetUniformLocation, GLint, (GLuint, const GLchar*))                                                     \
  X(glGetError, GLenum, ())                                                                                   \
  X(glLineWidth, void, (GLfloat))                                                                             \
  X(glLinkProgram, void, (GLuint))                                                                            \
  X(glPixelStorei, void, (GLenum, GLint))                                                                     \
  X(glReadPixels, void, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                              \
  X(glScissor, void, (GLint, GLint, GLsizei, GLsizei))                                                        \
  X(glShaderSource, void, (GLuint, GLsizei, const GLchar* const*, const GLint*))                              \
  X(glStencilFunc, void, (GLenum, GLint, GLuint))                                                             \
  X(glStencilFuncSeparate, void, (GLenum, GLenum, GLint, GLuint))                                             \
  X(glStencilMask, void, (GLuint))                                                                            \
  X(glStencilMaskSeparate, void, (GLenum, GLuint))                                                            \
  X(glStencilOp, void, (GLenum, GLenum, GLenum))                                                              \
  X(glStencilOpSeparate, void, (GLenum, GLenum, GLenum, GLenum))                                              \
  X(glTexImage2D, void, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))         \
  X(glTexParameteri, void, (GLenum, GLenum, GLint))                                                           \
  X(glTexSubImage2D, void, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))      \
  X(glUniform1f, void, (GLint, GLfloat))                                                                      \
  X(glUniform2f, void, (GLint, GLfloat, GLfloat))                                                             \
  X(glUniform3f, void, (GLint, GLfloat, GLfloat, GLfloat))                                                    \
  X(glUniform4f, void, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                                           \
  X(glUniform1i, void, (GLint, GLint))                                                                        \
  X(glUniform2i, void, (GLint, GLint, GLint))                                                                 \
  X(glUniform3i, void, (GLint, GLint, GLint, GLint))                                                          \
  X(glUniform4i, void, (GLint, GLint, GLint, GLint, GLint))                                                   \
  X(glUniform1fv, void, (GLint, GLsizei, const GLfloat*))                                                     \
  X(glUniform2fv, void, (GLint, GLsizei, const GLfloat*))                                                     \
  X(glUniform3fv, void, (GLint, GLsizei, const GLfloat*))                                                     \
  X(glUniform4fv, void, (GLint, GLsizei, const GLfloat*))                                                     \
  X(glUniform1iv, void, (GLint, GLsizei, const GLint*))                                                       \
  X(glUniform2iv, void, (GLint, GLsizei, const GLint*))                                                       \
  X(glUniform3iv, void, (GLint, GLsizei, const GLint*))                                                       \
  X(glUniform4iv, void, (GLint, GLsizei, const GLint*))                                                       \
  X(glUniformMatrix2fv, void, (GLint, GLsizei, GLboolean, const GLfloat*))                                    \
  X(glUniformMatrix3fv, void, (GLint, GLsizei, GLboolean, const GLfloat*))                                    \
  X(glUniformMatrix4fv, void, (GLint, GLsizei, GLboolean, const GLfloat*))                                    \
  X(glUseProgram, void, (GLuint))                                                                             \
  X(glVertexAttribPointer, void, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                    \
  X(glViewport, void, (GLint, GLint, GLsizei, GLsizei))                                                       \
  X(glGenVertexArrays, void, (GLsizei, GLuint*))                                                              \
  X(glBindVertexArray, void, (GLuint))                                                                        \
  X(glDeleteVertexArrays, void, (GLsizei, const GLuint*))

#define DECL(name, ret, args) static ret(GLAPI* p_##name) args = nullptr;
GL_FUNCS(DECL)
#undef DECL

namespace gles {

void load() {
#define LOAD(name, ret, args)                                                    \
  p_##name = reinterpret_cast<decltype(p_##name)>(platform::gl_proc(#name));     \
  if (!p_##name) rt::fatal("OpenGL function %s is missing from the driver", #name);
  GL_FUNCS(LOAD)
#undef LOAD
  p_glEnable(0x8642);  // GL_PROGRAM_POINT_SIZE: gl_PointSize works like on GLES
  rt::log("[gl] %s / %s / %s", p_glGetString(0x1F00), p_glGetString(0x1F01), p_glGetString(0x1F02));
}

// Save the current back buffer as a 24-bit BMP (bottom-up rows, like GL).
void screenshot(const char* path, int w, int h) {
  std::vector<u8> px((size_t)w * h * 3);
  p_glPixelStorei(0x0D05, 1);                      // GL_PACK_ALIGNMENT
  p_glReadPixels(0, 0, w, h, 0x80E0, 0x1401, px.data());  // GL_BGR, GL_UNSIGNED_BYTE
  int row = (w * 3 + 3) & ~3;
  u32 size = 54 + (u32)row * h;
  std::vector<u8> f(size, 0);
  f[0] = 'B'; f[1] = 'M';
  std::memcpy(&f[2], &size, 4);
  u32 off = 54, hdr = 40, pixbytes = (u32)row * h;
  u16 planes = 1, bpp = 24;
  std::memcpy(&f[10], &off, 4);
  std::memcpy(&f[14], &hdr, 4);
  std::memcpy(&f[18], &w, 4);
  std::memcpy(&f[22], &h, 4);
  std::memcpy(&f[26], &planes, 2);
  std::memcpy(&f[28], &bpp, 2);
  std::memcpy(&f[34], &pixbytes, 4);
  for (int y = 0; y < h; y++) std::memcpy(&f[54 + (size_t)y * row], &px[(size_t)y * w * 3], (size_t)w * 3);
  FILE* out = fopen(path, "wb");
  if (!out) return;
  fwrite(f.data(), 1, f.size(), out);
  fclose(out);
  rt::log("[gl] screenshot saved to %s", path);
}

}  // namespace gles

namespace {

// Strings handed to the guest must live in guest memory.
u64 guest_string(GLenum name) {
  static std::unordered_map<GLenum, u64> cache;
  auto it = cache.find(name);
  if (it != cache.end()) return it->second;
  std::string s;
  switch (name) {
    case 0x1F00: s = reinterpret_cast<const char*>(p_glGetString(name)); break;  // GL_VENDOR
    case 0x1F01: s = reinterpret_cast<const char*>(p_glGetString(name)); break;  // GL_RENDERER
    case 0x1F02: s = "OpenGL ES 2.0 dokkan_loader"; break;                      // GL_VERSION
    case 0x8B8C: s = "OpenGL ES GLSL ES 1.00"; break;                           // GL_SHADING_LANGUAGE_VERSION
    case 0x1F03:                                                                 // GL_EXTENSIONS
      s = "GL_OES_vertex_array_object GL_OES_packed_depth_stencil GL_OES_depth24 GL_OES_rgb8_rgba8 "
          "GL_OES_texture_npot GL_OES_element_index_uint GL_EXT_texture_format_BGRA8888 GL_OES_standard_derivatives";
      break;
    default: return 0;
  }
  return cache[name] = rt::data_str(s);
}

// GLSL ES 1.00 -> GLSL 1.20.
std::string translate_shader(const std::string& src) {
  static const std::regex precision_stmt(R"(\bprecision\s+(lowp|mediump|highp)\s+\w+\s*;)");
  static const std::regex version_line(R"(#version[^\n]*)");
  static const std::regex oes_ext(R"(#extension\s+GL_OES_standard_derivatives[^\n]*)");
  std::string s = std::regex_replace(src, version_line, "");
  s = std::regex_replace(s, precision_stmt, "");
  s = std::regex_replace(s, oes_ext, "");
  return "#version 120\n#define lowp\n#define mediump\n#define highp\n#define GL_ES 1\n" + s;
}

}  // namespace

// ---- straightforward forwards ----
STUB(glActiveTexture) { p_glActiveTexture((GLenum)c.x(0)); }
STUB(glAttachShader) { p_glAttachShader((GLuint)c.x(0), (GLuint)c.x(1)); }
STUB(glBindBuffer) { p_glBindBuffer((GLenum)c.x(0), (GLuint)c.x(1)); }
STUB(glBindFramebuffer) { p_glBindFramebuffer((GLenum)c.x(0), (GLuint)c.x(1)); }
STUB(glBindTexture) { p_glBindTexture((GLenum)c.x(0), (GLuint)c.x(1)); }
STUB(glBlendEquationSeparate) { p_glBlendEquationSeparate((GLenum)c.x(0), (GLenum)c.x(1)); }
STUB(glBlendFuncSeparate) { p_glBlendFuncSeparate((GLenum)c.x(0), (GLenum)c.x(1), (GLenum)c.x(2), (GLenum)c.x(3)); }
STUB(glBufferData) { p_glBufferData((GLenum)c.x(0), (GLsizeiptr)c.x(1), ptr(c.x(2)), (GLenum)c.x(3)); }
STUB(glBufferSubData) { p_glBufferSubData((GLenum)c.x(0), (GLintptr)c.x(1), (GLsizeiptr)c.x(2), ptr(c.x(3))); }
STUB(glClear) { p_glClear((GLbitfield)c.x(0)); }
STUB(glClearColor) { p_glClearColor(c.f(0), c.f(1), c.f(2), c.f(3)); }
STUB(glClearDepthf) { p_glClearDepth(c.f(0)); }
STUB(glClearStencil) { p_glClearStencil(c.i(0)); }
STUB(glColorMask) { p_glColorMask((GLboolean)c.x(0), (GLboolean)c.x(1), (GLboolean)c.x(2), (GLboolean)c.x(3)); }
STUB(glCompressedTexImage2D) {
  GLenum fmt = (GLenum)c.x(2);
  if (fmt == 0x8D64) rt::log("[gl] ETC1 texture upload: not supported by desktop GL yet");
  p_glCompressedTexImage2D((GLenum)c.x(0), c.i(1), fmt, c.i(3), c.i(4), c.i(5), c.i(6), ptr(c.x(7)));
}
STUB(glCompressedTexSubImage2D) {
  p_glCompressedTexSubImage2D((GLenum)c.x(0), c.i(1), c.i(2), c.i(3), c.i(4), c.i(5), (GLenum)c.x(6), c.i(7), ptr(c.stack(0)));
}
STUB(glCreateProgram) { c.ret(p_glCreateProgram()); }
STUB(glCreateShader) { c.ret(p_glCreateShader((GLenum)c.x(0))); }
STUB(glCullFace) { p_glCullFace((GLenum)c.x(0)); }
STUB(glDeleteBuffers) { p_glDeleteBuffers(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glDeleteFramebuffers) { p_glDeleteFramebuffers(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glDeleteProgram) { p_glDeleteProgram((GLuint)c.x(0)); }
STUB(glDeleteShader) { p_glDeleteShader((GLuint)c.x(0)); }
STUB(glDeleteTextures) { p_glDeleteTextures(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glDepthFunc) { p_glDepthFunc((GLenum)c.x(0)); }
STUB(glDepthMask) { p_glDepthMask((GLboolean)c.x(0)); }
STUB(glDisable) { p_glDisable((GLenum)c.x(0)); }
STUB(glDrawArrays) { p_glDrawArrays((GLenum)c.x(0), c.i(1), c.i(2)); }
STUB(glDrawElements) { p_glDrawElements((GLenum)c.x(0), c.i(1), (GLenum)c.x(2), ptr(c.x(3))); }
STUB(glEnable) { p_glEnable((GLenum)c.x(0)); }
STUB(glEnableVertexAttribArray) { p_glEnableVertexAttribArray((GLuint)c.x(0)); }
STUB(glDisableVertexAttribArray) { p_glDisableVertexAttribArray((GLuint)c.x(0)); }
STUB(glFlush) { p_glFlush(); }
STUB(glFramebufferTexture2D) { p_glFramebufferTexture2D((GLenum)c.x(0), (GLenum)c.x(1), (GLenum)c.x(2), (GLuint)c.x(3), c.i(4)); }
STUB(glFrontFace) { p_glFrontFace((GLenum)c.x(0)); }
STUB(glGenBuffers) { p_glGenBuffers(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glGenerateMipmap) { p_glGenerateMipmap((GLenum)c.x(0)); }
STUB(glGenFramebuffers) { p_glGenFramebuffers(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glGenTextures) { p_glGenTextures(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glGetActiveAttrib) {
  p_glGetActiveAttrib((GLuint)c.x(0), (GLuint)c.x(1), c.i(2), ptr<GLsizei>(c.x(3)), ptr<GLint>(c.x(4)), ptr<GLenum>(c.x(5)), ptr<GLchar>(c.x(6)));
}
STUB(glGetActiveUniform) {
  p_glGetActiveUniform((GLuint)c.x(0), (GLuint)c.x(1), c.i(2), ptr<GLsizei>(c.x(3)), ptr<GLint>(c.x(4)), ptr<GLenum>(c.x(5)), ptr<GLchar>(c.x(6)));
}
STUB(glGetAttribLocation) { c.reti(p_glGetAttribLocation((GLuint)c.x(0), c.s(1))); }
STUB(glGetBooleanv) { p_glGetBooleanv((GLenum)c.x(0), ptr<GLboolean>(c.x(1))); }
STUB(glGetFloatv) { p_glGetFloatv((GLenum)c.x(0), ptr<GLfloat>(c.x(1))); }
STUB(glGetIntegerv) {
  GLenum p = (GLenum)c.x(0);
  switch (p) {  // GLES-only limits, answered with typical mobile values
    case 0x8DFB: wr<GLint>(c.x(1), 256); return;  // GL_MAX_VERTEX_UNIFORM_VECTORS
    case 0x8DFC: wr<GLint>(c.x(1), 15); return;   // GL_MAX_VARYING_VECTORS
    case 0x8DFD: wr<GLint>(c.x(1), 224); return;  // GL_MAX_FRAGMENT_UNIFORM_VECTORS
    case 0x8DF8: wr<GLint>(c.x(1), 0); return;    // GL_SHADER_BINARY_FORMATS / count
    case 0x8DF9: wr<GLint>(c.x(1), 0); return;    // GL_NUM_SHADER_BINARY_FORMATS
    default: p_glGetIntegerv(p, ptr<GLint>(c.x(1)));
  }
}
STUB(glGetProgramiv) { p_glGetProgramiv((GLuint)c.x(0), (GLenum)c.x(1), ptr<GLint>(c.x(2))); }
STUB(glGetShaderiv) { p_glGetShaderiv((GLuint)c.x(0), (GLenum)c.x(1), ptr<GLint>(c.x(2))); }
STUB(glGetShaderInfoLog) { p_glGetShaderInfoLog((GLuint)c.x(0), c.i(1), ptr<GLsizei>(c.x(2)), ptr<GLchar>(c.x(3))); }
STUB(glGetProgramInfoLog) { p_glGetProgramInfoLog((GLuint)c.x(0), c.i(1), ptr<GLsizei>(c.x(2)), ptr<GLchar>(c.x(3))); }
STUB(glGetString) { c.ret(guest_string((GLenum)c.x(0))); }
STUB(glGetUniformLocation) { c.reti(p_glGetUniformLocation((GLuint)c.x(0), c.s(1))); }
STUB(glGetError) { c.ret(p_glGetError()); }
STUB(glLineWidth) { p_glLineWidth(c.f(0)); }
STUB(glLinkProgram) {
  GLuint prog = (GLuint)c.x(0);
  p_glLinkProgram(prog);
  GLint ok = 0;
  p_glGetProgramiv(prog, 0x8B82, &ok);  // GL_LINK_STATUS
  if (!ok) {
    char log[2048] = {};
    p_glGetProgramInfoLog(prog, sizeof log, nullptr, log);
    rt::log("[gl] program %u failed to link: %s", prog, log);
  }
}
STUB(glPixelStorei) { p_glPixelStorei((GLenum)c.x(0), c.i(1)); }
STUB(glReadPixels) { p_glReadPixels(c.i(0), c.i(1), c.i(2), c.i(3), (GLenum)c.x(4), (GLenum)c.x(5), ptr(c.x(6))); }
STUB(glScissor) { p_glScissor(c.i(0), c.i(1), c.i(2), c.i(3)); }
STUB(glStencilFunc) { p_glStencilFunc((GLenum)c.x(0), c.i(1), (GLuint)c.x(2)); }
STUB(glStencilFuncSeparate) { p_glStencilFuncSeparate((GLenum)c.x(0), (GLenum)c.x(1), c.i(2), (GLuint)c.x(3)); }
STUB(glStencilMask) { p_glStencilMask((GLuint)c.x(0)); }
STUB(glStencilMaskSeparate) { p_glStencilMaskSeparate((GLenum)c.x(0), (GLuint)c.x(1)); }
STUB(glStencilOp) { p_glStencilOp((GLenum)c.x(0), (GLenum)c.x(1), (GLenum)c.x(2)); }
STUB(glStencilOpSeparate) { p_glStencilOpSeparate((GLenum)c.x(0), (GLenum)c.x(1), (GLenum)c.x(2), (GLenum)c.x(3)); }
STUB(glTexImage2D) {
  p_glTexImage2D((GLenum)c.x(0), c.i(1), c.i(2), c.i(3), c.i(4), c.i(5), (GLenum)c.x(6), (GLenum)c.x(7), ptr(c.stack(0)));
}
STUB(glTexParameteri) { p_glTexParameteri((GLenum)c.x(0), (GLenum)c.x(1), c.i(2)); }
STUB(glTexSubImage2D) {
  p_glTexSubImage2D((GLenum)c.x(0), c.i(1), c.i(2), c.i(3), c.i(4), c.i(5), (GLenum)c.x(6), (GLenum)c.x(7), ptr(c.stack(0)));
}
STUB(glUniform1f) { p_glUniform1f(c.i(0), c.f(0)); }
STUB(glUniform2f) { p_glUniform2f(c.i(0), c.f(0), c.f(1)); }
STUB(glUniform3f) { p_glUniform3f(c.i(0), c.f(0), c.f(1), c.f(2)); }
STUB(glUniform4f) { p_glUniform4f(c.i(0), c.f(0), c.f(1), c.f(2), c.f(3)); }
STUB(glUniform1i) { p_glUniform1i(c.i(0), c.i(1)); }
STUB(glUniform2i) { p_glUniform2i(c.i(0), c.i(1), c.i(2)); }
STUB(glUniform3i) { p_glUniform3i(c.i(0), c.i(1), c.i(2), c.i(3)); }
STUB(glUniform4i) { p_glUniform4i(c.i(0), c.i(1), c.i(2), c.i(3), c.i(4)); }
STUB(glUniform1fv) { p_glUniform1fv(c.i(0), c.i(1), ptr<GLfloat>(c.x(2))); }
STUB(glUniform2fv) { p_glUniform2fv(c.i(0), c.i(1), ptr<GLfloat>(c.x(2))); }
STUB(glUniform3fv) { p_glUniform3fv(c.i(0), c.i(1), ptr<GLfloat>(c.x(2))); }
STUB(glUniform4fv) { p_glUniform4fv(c.i(0), c.i(1), ptr<GLfloat>(c.x(2))); }
STUB(glUniform1iv) { p_glUniform1iv(c.i(0), c.i(1), ptr<GLint>(c.x(2))); }
STUB(glUniform2iv) { p_glUniform2iv(c.i(0), c.i(1), ptr<GLint>(c.x(2))); }
STUB(glUniform3iv) { p_glUniform3iv(c.i(0), c.i(1), ptr<GLint>(c.x(2))); }
STUB(glUniform4iv) { p_glUniform4iv(c.i(0), c.i(1), ptr<GLint>(c.x(2))); }
STUB(glUniformMatrix2fv) { p_glUniformMatrix2fv(c.i(0), c.i(1), (GLboolean)c.x(2), ptr<GLfloat>(c.x(3))); }
STUB(glUniformMatrix3fv) { p_glUniformMatrix3fv(c.i(0), c.i(1), (GLboolean)c.x(2), ptr<GLfloat>(c.x(3))); }
STUB(glUniformMatrix4fv) { p_glUniformMatrix4fv(c.i(0), c.i(1), (GLboolean)c.x(2), ptr<GLfloat>(c.x(3))); }
STUB(glUseProgram) { p_glUseProgram((GLuint)c.x(0)); }
STUB(glVertexAttribPointer) {
  p_glVertexAttribPointer((GLuint)c.x(0), c.i(1), (GLenum)c.x(2), (GLboolean)c.x(3), c.i(4), ptr(c.x(5)));
}
STUB(glViewport) { p_glViewport(c.i(0), c.i(1), c.i(2), c.i(3)); }

// ---- shaders: translate GLSL ES to desktop GLSL ----
STUB(glShaderSource) {
  GLuint sh = (GLuint)c.x(0);
  GLsizei n = c.i(1);
  u64 strs = c.x(2), lens = c.x(3);
  std::string src;
  for (GLsizei i = 0; i < n; i++) {
    const char* p = ptr<char>(rd<u64>(strs + 8ull * i));
    GLint l = lens ? rd<GLint>(lens + 4ull * i) : -1;
    src += l < 0 ? std::string(p) : std::string(p, (size_t)l);
  }
  std::string out = translate_shader(src);
  const char* o = out.c_str();
  p_glShaderSource(sh, 1, &o, nullptr);
}
STUB(glCompileShader) {
  GLuint sh = (GLuint)c.x(0);
  p_glCompileShader(sh);
  GLint ok = 0;
  p_glGetShaderiv(sh, 0x8B81, &ok);  // GL_COMPILE_STATUS
  if (!ok) {
    char log[2048] = {};
    p_glGetShaderInfoLog(sh, sizeof log, nullptr, log);
    rt::log("[gl] shader %u failed to compile: %s", sh, log);
  }
}

// ---- extensions reachable through eglGetProcAddress ----
STUB(glGenVertexArraysOES) { p_glGenVertexArrays(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glBindVertexArrayOES) { p_glBindVertexArray((GLuint)c.x(0)); }
STUB(glDeleteVertexArraysOES) { p_glDeleteVertexArrays(c.i(0), ptr<GLuint>(c.x(1))); }
STUB(glDiscardFramebufferEXT) {}

STUB(eglGetProcAddress) {
  std::string name = c.s(0);
  u64 a = rt::has_handler(name) ? rt::stub_for(name) : 0;
  rt::log("[egl] eglGetProcAddress(%s) -> %s", name.c_str(), a ? "ok" : "null");
  c.ret(a);
}
