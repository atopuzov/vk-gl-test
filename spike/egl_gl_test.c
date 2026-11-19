// Spike: Mesa EGL (surfaceless) + desktop GL 3.3 core on Zink, render to FBO, read back.
#define GL_GLEXT_PROTOTYPES 0
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <stdio.h>
#include <stdlib.h>

#define LOAD(T, n) T n = (T)eglGetProcAddress(#n); if (!n) { fprintf(stderr, "missing %s\n", #n); return 1; }

int main(void) {
  PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplay =
      (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
  EGLDisplay dpy = getPlatformDisplay
      ? getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL)
      : EGL_NO_DISPLAY;
  if (dpy == EGL_NO_DISPLAY) { fprintf(stderr, "no surfaceless display (0x%x)\n", eglGetError()); return 1; }
  EGLint maj, min;
  if (!eglInitialize(dpy, &maj, &min)) { fprintf(stderr, "eglInitialize failed 0x%x\n", eglGetError()); return 1; }
  printf("EGL %d.%d  vendor=%s\n", maj, min, eglQueryString(dpy, EGL_VENDOR));
  eglBindAPI(EGL_OPENGL_API);
  const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
  EGLConfig cfg; EGLint n = 0;
  if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || n < 1) {
    // surfaceless: try config without surface type
    const EGLint a2[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
    if (!eglChooseConfig(dpy, a2, &cfg, 1, &n) || n < 1) { fprintf(stderr, "no config 0x%x\n", eglGetError()); return 1; }
  }
  static const int tries[][3] = { {4,6,1},{4,5,1},{4,1,1},{4,0,1},{3,3,1},{3,2,1},{3,1,0},{3,0,0},{2,1,0} };
  EGLContext ctx = EGL_NO_CONTEXT;
  for (unsigned i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
    EGLint a[] = { EGL_CONTEXT_MAJOR_VERSION, tries[i][0], EGL_CONTEXT_MINOR_VERSION, tries[i][1],
                   EGL_CONTEXT_OPENGL_PROFILE_MASK,
                   tries[i][2] ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT,
                   EGL_NONE };
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, a);
    printf("try GL %d.%d %s: %s (0x%x)\n", tries[i][0], tries[i][1], tries[i][2] ? "core" : "compat",
           ctx == EGL_NO_CONTEXT ? "fail" : "OK", eglGetError());
    if (ctx != EGL_NO_CONTEXT) break;
  }
  if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "no context\n"); return 1; }
  if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) { fprintf(stderr, "makeCurrent failed 0x%x\n", eglGetError()); return 1; }

  LOAD(PFNGLGETSTRINGPROC, glGetString)
  LOAD(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)
  LOAD(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)
  LOAD(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers)
  LOAD(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer)
  LOAD(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage)
  LOAD(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)
  LOAD(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)
  LOAD(PFNGLCLEARCOLORPROC, glClearColor)
  LOAD(PFNGLCLEARPROC, glClear)
  LOAD(PFNGLREADPIXELSPROC, glReadPixels)
  printf("GL_VENDOR   : %s\nGL_RENDERER : %s\nGL_VERSION  : %s\nGLSL        : %s\n",
         glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION),
         glGetString(GL_SHADING_LANGUAGE_VERSION));

  GLuint fbo, rb;
  glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(1, &rb); glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 64);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "FBO incomplete\n"); return 1; }
  glClearColor(0.25f, 0.5f, 0.75f, 1.0f); glClear(GL_COLOR_BUFFER_BIT);
  unsigned char px[4] = {0};
  glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
  printf("pixel(32,32) = %u %u %u %u (expect ~64 128 191 255)\n", px[0], px[1], px[2], px[3]);
  return (px[0] > 60 && px[0] < 68 && px[2] > 187 && px[2] < 195) ? 0 : 2;
}
