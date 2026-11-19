// OpenGL context creation for Mesa Zink on macOS: a surfaceless EGL context (no window), with GL
// functions loaded through GLAD using eglGetProcAddress. SDL is not involved (see
// docs/ARCHITECTURE.md for why). The caller renders into its own FBO.
#pragma once

#include <string>

namespace glctx {

struct Config {
  int major = 3;
  int minor = 3;
  bool core_profile = true;  // ignored (compatibility is used) when major < 3
  bool debug = false;        // request an EGL debug context
};

struct Info {
  std::string vendor, renderer, version, glsl;
};

class Context {
 public:
  Context() = default;
  ~Context() { destroy(); }
  Context(const Context &) = delete;
  Context &operator=(const Context &) = delete;

  // Creates the context, makes it current on the calling thread and loads the GL functions.
  // Call configure_environment() (runtime_env.h) first. Returns false and sets `error` on failure.
  bool create(const Config &config, std::string &error);
  void destroy();

  bool valid() const { return context_ != nullptr; }
  const Info &info() const { return info_; }
  // True when the GL implementation is Zink (checked from GL_RENDERER).
  bool is_zink() const { return info_.renderer.find("zink") != std::string::npos; }

 private:
  void *display_ = nullptr;  // EGLDisplay
  void *context_ = nullptr;  // EGLContext
  Info info_;
};

}  // namespace glctx
