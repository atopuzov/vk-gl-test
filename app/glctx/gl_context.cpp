#include "glctx/gl_context.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <glad/gl.h>

#include <cstdio>
#include <vector>

namespace glctx {

namespace {
std::string egl_error(const char *what) {
  char buf[96];
  std::snprintf(buf, sizeof buf, "%s (EGL error 0x%x)", what, static_cast<unsigned>(eglGetError()));
  return buf;
}
std::string str(const GLubyte *s) { return s ? reinterpret_cast<const char *>(s) : ""; }
}  // namespace

bool Context::create(const Config &config, std::string &error) {
  destroy();

  // Mesa's EGL on macOS has no window-system platform; only "surfaceless" gives a GL context here.
  auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
      eglGetProcAddress("eglGetPlatformDisplayEXT"));
  EGLDisplay dpy = get_platform_display
                       ? get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr)
                       : EGL_NO_DISPLAY;
  if (dpy == EGL_NO_DISPLAY) {
    error = egl_error("no surfaceless EGL display");
    return false;
  }
  EGLint egl_major = 0, egl_minor = 0;
  if (!eglInitialize(dpy, &egl_major, &egl_minor)) {
    error = egl_error("eglInitialize failed");
    return false;
  }

  // Desktop GL (not GLES). The pbuffer bit is what makes Mesa return a config on a surfaceless display;
  // no pbuffer is ever created.
  eglBindAPI(EGL_OPENGL_API);
  const EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                                   EGL_OPENGL_BIT, EGL_NONE};
  EGLConfig egl_config;
  EGLint config_count = 0;
  if (!eglChooseConfig(dpy, config_attribs, &egl_config, 1, &config_count) || config_count < 1) {
    error = egl_error("no suitable EGL config");
    return false;
  }

  // Version and profile are the EGL equivalent of SDL_GL_CONTEXT_MAJOR/MINOR_VERSION and PROFILE_MASK.
  std::vector<EGLint> attribs = {EGL_CONTEXT_MAJOR_VERSION, config.major, EGL_CONTEXT_MINOR_VERSION,
                                 config.minor};
  if (config.major >= 3) {
    attribs.push_back(EGL_CONTEXT_OPENGL_PROFILE_MASK);
    attribs.push_back(config.core_profile ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT
                                          : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT);
  }
  if (config.debug) {
    attribs.push_back(EGL_CONTEXT_OPENGL_DEBUG);
    attribs.push_back(EGL_TRUE);
  }
  attribs.push_back(EGL_NONE);
  EGLContext ctx = eglCreateContext(dpy, egl_config, EGL_NO_CONTEXT, attribs.data());
  if (ctx == EGL_NO_CONTEXT) {
    char what[64];
    std::snprintf(what, sizeof what, "could not create a GL %d.%d %s context", config.major,
                  config.minor, config.core_profile ? "core" : "compatibility");
    error = egl_error(what);
    return false;
  }
  if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
    error = egl_error("eglMakeCurrent failed");
    eglDestroyContext(dpy, ctx);
    return false;
  }

  // There is no libGL to link: resolve every GL function through EGL.
  if (!gladLoadGL(reinterpret_cast<GLADloadfunc>(eglGetProcAddress))) {
    error = "gladLoadGL failed (could not resolve GL functions through eglGetProcAddress)";
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    return false;
  }

  display_ = dpy;
  context_ = ctx;
  info_ = {str(glGetString(GL_VENDOR)), str(glGetString(GL_RENDERER)), str(glGetString(GL_VERSION)),
           str(glGetString(GL_SHADING_LANGUAGE_VERSION))};
  return true;
}

void Context::destroy() {
  if (!context_) return;
  auto dpy = static_cast<EGLDisplay>(display_);
  eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(dpy, static_cast<EGLContext>(context_));
  display_ = context_ = nullptr;
  info_ = {};
}

}  // namespace glctx
