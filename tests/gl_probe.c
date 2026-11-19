// GL context ladder and info over Mesa EGL (surfaceless), plain C with no dependencies.
// Usage: gl_probe <ladder|info>
// `ladder` tries core 4.6 down to compat 2.1 and prints which contexts can be created; `info` prints the
// GL strings and a few extension flags of the best one. Run it with and without MESA_GL_VERSION_OVERRIDE to
// compare. Output is "key=value" lines. The behaviour tests (transform feedback, geometry, tessellation, ...)
// live in gl_sweep.cpp.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_FUNCS(X)                                                                         \
  X(PFNGLGETSTRINGPROC, glGetString) X(PFNGLGETSTRINGIPROC, glGetStringi)                   \
  X(PFNGLGETINTEGERVPROC, glGetIntegerv) X(PFNGLGETERRORPROC, glGetError)                   \
  X(PFNGLENABLEPROC, glEnable) X(PFNGLDISABLEPROC, glDisable)                               \
  X(PFNGLVIEWPORTPROC, glViewport) X(PFNGLCLEARCOLORPROC, glClearColor)                     \
  X(PFNGLCLEARPROC, glClear) X(PFNGLREADPIXELSPROC, glReadPixels)                           \
  X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
  X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
  X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage)                                    \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)                            \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)                              \
  X(PFNGLCREATESHADERPROC, glCreateShader) X(PFNGLSHADERSOURCEPROC, glShaderSource)         \
  X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv)         \
  X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
  X(PFNGLATTACHSHADERPROC, glAttachShader) X(PFNGLLINKPROGRAMPROC, glLinkProgram)           \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
  X(PFNGLUSEPROGRAMPROC, glUseProgram)                                                      \
  X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
  X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer)                 \
  X(PFNGLBUFFERDATAPROC, glBufferData) X(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData)     \
  X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase)                                              \
  X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                                    \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                            \
  X(PFNGLDRAWARRAYSPROC, glDrawArrays) X(PFNGLPATCHPARAMETERIPROC, glPatchParameteri)       \
  X(PFNGLTRANSFORMFEEDBACKVARYINGSPROC, glTransformFeedbackVaryings)                        \
  X(PFNGLBEGINTRANSFORMFEEDBACKPROC, glBeginTransformFeedback)                              \
  X(PFNGLENDTRANSFORMFEEDBACKPROC, glEndTransformFeedback)

#define DECL(T, n) static T n;
GL_FUNCS(DECL)
#undef DECL
static void load_gl(void) {
#define LOADFN(T, n) n = (T)eglGetProcAddress(#n);
  GL_FUNCS(LOADFN)
#undef LOADFN
}

static EGLDisplay dpy;
static int ctx_major, ctx_minor, ctx_core;

static int create_context(int print_ladder) {
  PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
  dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
  EGLint maj, min;
  if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &maj, &min)) {
    printf("gl.error=eglInitialize failed (0x%x)\n", eglGetError());
    return 0;
  }
  eglBindAPI(EGL_OPENGL_API);
  const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
  EGLConfig cfg; EGLint n = 0;
  if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) { printf("gl.error=no EGL config\n"); return 0; }
  static const int tries[][3] = {{4,6,1},{4,5,1},{4,4,1},{4,3,1},{4,2,1},{4,1,1},{4,0,1},{3,3,1},
                                 {3,2,1},{3,1,0},{3,0,0},{2,1,0}};
  int found = 0;
  for (unsigned i = 0; i < sizeof tries / sizeof *tries; i++) {
    EGLint a[] = {EGL_CONTEXT_MAJOR_VERSION, tries[i][0], EGL_CONTEXT_MINOR_VERSION, tries[i][1],
                  EGL_CONTEXT_OPENGL_PROFILE_MASK,
                  tries[i][2] ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT,
                  EGL_NONE};
    EGLContext c = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, a);
    if (print_ladder)
      printf("gl.ctx.%d.%d.%s=%s\n", tries[i][0], tries[i][1], tries[i][2] ? "core" : "compat", c == EGL_NO_CONTEXT ? "fail" : "ok");
    if (c == EGL_NO_CONTEXT) continue;
    if (found) { eglDestroyContext(dpy, c); continue; }
    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, c)) continue;
    ctx_major = tries[i][0]; ctx_minor = tries[i][1]; ctx_core = tries[i][2];
    found = 1;
    if (!print_ladder) break;
  }
  if (!found) { printf("gl.error=no context could be created\n"); return 0; }
  load_gl();
  return 1;
}

static int version_at_least(int maj, int min) { return ctx_major > maj || (ctx_major == maj && ctx_minor >= min); }

static void print_info(void) {
  printf("gl.context=%d.%d %s\n", ctx_major, ctx_minor, ctx_core ? "core" : "compat");
  printf("gl.vendor=%s\ngl.renderer=%s\ngl.version=%s\ngl.glsl=%s\n", glGetString(GL_VENDOR), glGetString(GL_RENDERER),
         glGetString(GL_VERSION), glGetString(GL_SHADING_LANGUAGE_VERSION));
  static const char *names[] = {"GL_EXT_transform_feedback", "GL_ARB_transform_feedback2", "GL_ARB_transform_feedback3",
                                "GL_ARB_geometry_shader4", "GL_ARB_tessellation_shader", "GL_ARB_gpu_shader5",
                                "GL_ARB_texture_storage", "GL_ARB_vertex_array_object"};
  for (unsigned k = 0; k < sizeof names / sizeof *names; k++) {
    int found = 0;
    if (ctx_major >= 3 && glGetStringi) {
      GLint cnt = 0; glGetIntegerv(GL_NUM_EXTENSIONS, &cnt);
      for (GLint i = 0; i < cnt && !found; i++) found = !strcmp((const char *)glGetStringi(GL_EXTENSIONS, i), names[k]);
    } else {
      const char *all = (const char *)glGetString(GL_EXTENSIONS);
      found = all && strstr(all, names[k]) != NULL;
    }
    printf("gl.ext.%s=%s\n", names[k], found ? "yes" : "no");
  }
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "info";
  int ladder = !strcmp(mode, "ladder");
  if (!ladder && strcmp(mode, "info")) {
    fprintf(stderr, "usage: %s ladder|info\n(behaviour tests live in gl_sweep)\n", argv[0]);
    return 2;
  }
  if (!create_context(ladder)) return 1;
  print_info();
  return 0;
}
