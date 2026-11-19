#include "glctx/sdl_gl_context.h"

#include <SDL3/SDL.h>
#include <glad/gl.h>

namespace glctx {

namespace {
std::string str(const GLubyte *s) { return s ? reinterpret_cast<const char *>(s) : ""; }
}  // namespace

bool SdlContext::create(const Config &config, const char *title, int width, int height,
                        unsigned long long window_flags, std::string &error) {
  destroy();

  // These are the attributes the usual SDL/OpenGL application sets before creating the window.
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, config.major);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, config.minor);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      config.core_profile ? SDL_GL_CONTEXT_PROFILE_CORE : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, config.debug ? SDL_GL_CONTEXT_DEBUG_FLAG : 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

  window_ = SDL_CreateWindow(title, width, height, static_cast<SDL_WindowFlags>(window_flags) | SDL_WINDOW_OPENGL);
  if (!window_) {
    error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
    return false;
  }
  SDL_GLContext ctx = SDL_GL_CreateContext(window_);
  if (!ctx) {
    error = std::string("SDL_GL_CreateContext failed: ") + SDL_GetError();
    destroy();
    return false;
  }
  context_ = ctx;
  if (!SDL_GL_MakeCurrent(window_, ctx)) {
    error = std::string("SDL_GL_MakeCurrent failed: ") + SDL_GetError();
    destroy();
    return false;
  }
  if (!gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress))) {
    error = "gladLoadGL failed (could not resolve GL functions through SDL_GL_GetProcAddress)";
    destroy();
    return false;
  }
  info_ = {str(glGetString(GL_VENDOR)), str(glGetString(GL_RENDERER)), str(glGetString(GL_VERSION)),
           str(glGetString(GL_SHADING_LANGUAGE_VERSION))};
  return true;
}

void SdlContext::destroy() {
  if (context_) {
    SDL_GL_DestroyContext(static_cast<SDL_GLContext>(context_));
    context_ = nullptr;
  }
  if (window_) {
    SDL_DestroyWindow(window_);
    window_ = nullptr;
  }
  info_ = {};
}

void SdlContext::set_vsync(bool on) { SDL_GL_SetSwapInterval(on ? 1 : 0); }

void SdlContext::swap() {
  if (window_) SDL_GL_SwapWindow(window_);
}

}  // namespace glctx
