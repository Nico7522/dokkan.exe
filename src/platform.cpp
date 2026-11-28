#include "platform.h"

#include <windows.h>

#include <GLFW/glfw3.h>

#include "runtime.h"

namespace platform {
namespace {
GLFWwindow* g_win = nullptr;
DWORD g_owner = 0;  // thread that owns the window
std::vector<Input> g_events;
bool g_down = false;

void to_fb(double& x, double& y) {
  int ww, wh, fw, fh;
  glfwGetWindowSize(g_win, &ww, &wh);
  glfwGetFramebufferSize(g_win, &fw, &fh);
  if (ww > 0 && wh > 0) { x *= (double)fw / ww; y *= (double)fh / wh; }
}
}  // namespace

void init(int width, int height, const char* title) {
  glfwSetErrorCallback([](int code, const char* msg) { rt::log("[glfw] error %d: %s", code, msg); });
  if (!glfwInit()) rt::fatal("glfwInit failed");
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);  // compatibility context: client arrays, GL_ALPHA...
  glfwWindowHint(GLFW_DEPTH_BITS, 24);
  glfwWindowHint(GLFW_STENCIL_BITS, 8);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
  g_win = glfwCreateWindow(width, height, title, nullptr, nullptr);
  if (!g_win) rt::fatal("cannot create an OpenGL 3.0 window");
  glfwMakeContextCurrent(g_win);
  g_owner = GetCurrentThreadId();
  glfwSwapInterval(1);

  glfwSetMouseButtonCallback(g_win, [](GLFWwindow* w, int button, int action, int) {
    if (button != GLFW_MOUSE_BUTTON_LEFT) return;
    double x, y;
    glfwGetCursorPos(w, &x, &y);
    to_fb(x, y);
    g_down = action == GLFW_PRESS;
    g_events.push_back({g_down ? Input::DOWN : Input::UP, (float)x, (float)y});
  });
  glfwSetCursorPosCallback(g_win, [](GLFWwindow*, double x, double y) {
    if (!g_down) return;
    to_fb(x, y);
    g_events.push_back({Input::MOVE, (float)x, (float)y});
  });
  glfwSetKeyCallback(g_win, [](GLFWwindow*, int key, int, int action, int) {
    if ((key == GLFW_KEY_ESCAPE || key == GLFW_KEY_BACKSPACE) && action == GLFW_PRESS)
      g_events.push_back({Input::BACK_KEY, 0, 0});
  });
}

void framebuffer_size(int& w, int& h) { glfwGetFramebufferSize(g_win, &w, &h); }
bool should_close() { return glfwWindowShouldClose(g_win); }

std::vector<Input> poll() {
  glfwPollEvents();
  std::vector<Input> out;
  out.swap(g_events);
  return out;
}

void pump() {
  static ULONGLONG last = 0;
  if (!g_win || GetCurrentThreadId() != g_owner) return;
  ULONGLONG now = GetTickCount64();
  if (now - last < 50) return;
  last = now;
  glfwPollEvents();  // input callbacks just queue events for the next frame
}

void swap() { glfwSwapBuffers(g_win); }
void* gl_proc(const char* name) { return reinterpret_cast<void*>(glfwGetProcAddress(name)); }
void shutdown() { glfwTerminate(); }

}  // namespace platform
