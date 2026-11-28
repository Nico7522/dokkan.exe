cmake_minimum_required(VERSION 3.24)
project(dokkan_loader C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)

# Unicorn: CPU emulator, built for AArch64 only.
set(UNICORN_ARCH "aarch64" CACHE STRING "" FORCE)
set(UNICORN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(UNICORN_INSTALL OFF CACHE BOOL "" FORCE)
set(UNICORN_BUILD_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_Declare(unicorn
  GIT_REPOSITORY https://github.com/unicorn-engine/unicorn.git
  GIT_TAG 2.1.4
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(unicorn)

# GLFW: window + desktop OpenGL context.
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.4
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glfw)

add_executable(dokkan_loader
  src/main.cpp
  src/runtime.cpp
  src/heap.cpp
  src/elf_loader.cpp
  src/vfs.cpp
  src/gformat.cpp
  src/libc_stubs.cpp
  src/android_stubs.cpp
  src/jni.cpp
  src/java_bridge.cpp
  src/platform.cpp
  src/gles.cpp
  src/threads.cpp
  src/sles.cpp
  res/app.rc
)
target_link_libraries(dokkan_loader PRIVATE unicorn glfw opengl32 winmm)
target_compile_definitions(dokkan_loader PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
  target_compile_options(dokkan_loader PRIVATE /utf-8 /W3 /permissive-)
endif()
