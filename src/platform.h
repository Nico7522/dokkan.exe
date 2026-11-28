// Window, OpenGL context and input (GLFW).
#pragma once
#include <vector>

namespace platform {

struct Input {
  enum Type { DOWN, MOVE, UP, BACK_KEY } type;
  float x, y;
};

void init(int width, int height, const char* title);
void framebuffer_size(int& w, int& h);
bool should_close();
std::vector<Input> poll();
void swap();
void* gl_proc(const char* name);
void shutdown();

}  // namespace platform
