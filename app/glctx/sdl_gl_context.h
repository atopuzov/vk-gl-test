// "Native" OpenGL: a window plus GL context created through SDL's own GL API (on macOS that is Apple's
// OpenGL, CGL/NSOpenGL, up to 4.1 core). This is the conventional SDL path and is independent of Mesa and
// Vulkan. GL functions are loaded through GLAD with SDL_GL_GetProcAddress.
#pragma once

#include <string>

#include "glctx/gl_context.h"  // Config, Info

struct SDL_Window;

namespace glctx {

class SdlContext {
 public:
  SdlContext() = default;
  ~SdlContext() { destroy(); }
  SdlContext(const SdlContext &) = delete;
  SdlContext &operator=(const SdlContext &) = delete;

  // Creates a window with an OpenGL context of the requested version/profile and a 24-bit depth buffer,
  // makes it current and loads the GL functions. SDL must already be initialised (SDL_INIT_VIDEO).
  // `window_flags` are SDL_WindowFlags (SDL_WINDOW_OPENGL is added). On macOS a core 3.x request normally
  // returns the newest core context the driver offers (4.1); check info().version.
  bool create(const Config &config, const char *title, int width, int height, unsigned long long window_flags,
              std::string &error);
  void destroy();

  bool valid() const { return context_ != nullptr; }
  SDL_Window *window() const { return window_; }
  const Info &info() const { return info_; }
  void set_vsync(bool on);
  void swap();

 private:
  SDL_Window *window_ = nullptr;
  void *context_ = nullptr;  // SDL_GLContext
  Info info_;
};

}  // namespace glctx
