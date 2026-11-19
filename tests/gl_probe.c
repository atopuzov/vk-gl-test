// GL capability and behaviour probe over Mesa EGL (surfaceless).
// Usage: gl_probe <ladder|info|xfb|geometry|tess|glsl330|glsl410>
// Each run creates the highest context that works (core 4.6 down to compat 2.1), so run it with and
// without MESA_GL_VERSION_OVERRIDE to compare. Output is "key=value" lines. A test that cannot run on
// the context it got prints "skip". Run each test in its own process: a crash is itself a result.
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

static void first_line(char *s) { char *nl = strchr(s, '\n'); if (nl) *nl = 0; }

static GLuint compile(GLenum type, const char *src, char *err, size_t errn) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, NULL);
  glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { glGetShaderInfoLog(s, (GLsizei)errn, NULL, err); first_line(err); return 0; }
  return s;
}

static void setup_fbo(void) {
  GLuint fbo, rb;
  glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(1, &rb); glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 64);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  glViewport(0, 0, 64, 64);
  glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
}

// Compiles/links the given stages (NULL = absent), draws `count` vertices, reports the centre pixel.
// Expects green (0,255,0).
static void draw_test(const char *name, const char *vs, const char *tcs, const char *tes, const char *gs,
                      const char *fs, GLenum mode, int count) {
  char err[1024] = "";
  const char *src[5] = {vs, tcs, tes, gs, fs};
  const GLenum ty[5] = {GL_VERTEX_SHADER, GL_TESS_CONTROL_SHADER, GL_TESS_EVALUATION_SHADER, GL_GEOMETRY_SHADER, GL_FRAGMENT_SHADER};
  const char *sn[5] = {"vertex", "tess-control", "tess-evaluation", "geometry", "fragment"};
  GLuint prog = glCreateProgram();
  for (int i = 0; i < 5; i++) {
    if (!src[i]) continue;
    GLuint s = compile(ty[i], src[i], err, sizeof err);
    if (!s) { printf("gl.test.%s=fail (%s shader did not compile: %s)\n", name, sn[i], err); return; }
    glAttachShader(prog, s);
  }
  glLinkProgram(prog);
  GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) { glGetProgramInfoLog(prog, sizeof err, NULL, err); first_line(err); printf("gl.test.%s=fail (link: %s)\n", name, err); return; }
  GLuint vao; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
  setup_fbo();
  glUseProgram(prog);
  if (mode == GL_PATCHES) glPatchParameteri(GL_PATCH_VERTICES, 3);
  glDrawArrays(mode, 0, count);
  unsigned char px[4] = {0};
  glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
  GLenum e = glGetError();
  int good = px[0] == 0 && px[1] == 255 && px[2] == 0;
  printf("gl.test.%s=%s (centre pixel %u,%u,%u; glGetError=0x%x)\n", name, good ? "pass" : "fail", px[0], px[1], px[2], e);
}

static const char *VS_TRI =
    "void main(){ vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3)); gl_Position=vec4(p[gl_VertexID],0,1); }\n";
static const char *FS_GREEN = "out vec4 c; void main(){ c=vec4(0,1,0,1); }\n";

static char *with_version(const char *ver, const char *body) {
  char *s = malloc(strlen(ver) + strlen(body) + 2);
  sprintf(s, "%s\n%s", ver, body);
  return s;
}

static void test_xfb(void) {
  if (!version_at_least(3, 0)) { printf("gl.test.xfb=skip (context is GL %d.%d, needs 3.0)\n", ctx_major, ctx_minor); return; }
  if (!glBeginTransformFeedback || !glTransformFeedbackVaryings) { printf("gl.test.xfb=fail (entry points missing)\n"); return; }
  char err[1024] = "";
  GLuint vs = compile(GL_VERTEX_SHADER, "#version 330 core\nin float x; out float y; void main(){ y=x*2.0; gl_Position=vec4(0,0,0,1); }\n", err, sizeof err);
  GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, "#version 330 core\nout vec4 c; void main(){ c=vec4(1); }\n", err, sizeof err) : 0;
  if (!vs || !fs) { printf("gl.test.xfb=fail (compile: %s)\n", err); return; }
  GLuint prog = glCreateProgram();
  glAttachShader(prog, vs); glAttachShader(prog, fs);
  const char *varyings[] = {"y"};
  glTransformFeedbackVaryings(prog, 1, varyings, GL_INTERLEAVED_ATTRIBS);
  glLinkProgram(prog);
  GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) { glGetProgramInfoLog(prog, sizeof err, NULL, err); first_line(err); printf("gl.test.xfb=fail (link: %s)\n", err); return; }
  GLuint vao, in, out;
  glGenVertexArrays(1, &vao); glBindVertexArray(vao);
  float input[4] = {1, 2, 3, 4}, zeros[4] = {0};
  glGenBuffers(1, &in); glBindBuffer(GL_ARRAY_BUFFER, in); glBufferData(GL_ARRAY_BUFFER, sizeof input, input, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, NULL); glEnableVertexAttribArray(0);
  glGenBuffers(1, &out); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, out);
  glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof zeros, zeros, GL_STATIC_READ);
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, out);
  glUseProgram(prog);
  glEnable(GL_RASTERIZER_DISCARD);
  glBeginTransformFeedback(GL_POINTS);
  glDrawArrays(GL_POINTS, 0, 4);
  glEndTransformFeedback();
  glDisable(GL_RASTERIZER_DISCARD);
  float res[4] = {0};
  glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, out);
  glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof res, res);
  GLenum e = glGetError();
  int good = res[0] == 2 && res[1] == 4 && res[2] == 6 && res[3] == 8;
  printf("gl.test.xfb=%s (captured %g,%g,%g,%g, expected 2,4,6,8; glGetError=0x%x)\n", good ? "pass" : "fail", res[0], res[1], res[2], res[3], e);
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "info";
  int ladder = !strcmp(mode, "ladder");
  if (!create_context(ladder)) return 1;
  if (ladder || !strcmp(mode, "info")) { print_info(); return 0; }
  printf("gl.context=%d.%d %s\n", ctx_major, ctx_minor, ctx_core ? "core" : "compat");
  if (!strcmp(mode, "xfb")) { test_xfb(); return 0; }
  if (!strcmp(mode, "glsl330") || !strcmp(mode, "glsl410")) {
    int v410 = !strcmp(mode, "glsl410");
    if (!version_at_least(v410 ? 4 : 3, v410 ? 1 : 3)) { printf("gl.test.%s=skip (context is GL %d.%d)\n", mode, ctx_major, ctx_minor); return 0; }
    const char *ver = v410 ? "#version 410 core" : "#version 330 core";
    draw_test(mode, with_version(ver, VS_TRI), NULL, NULL, NULL, with_version(ver, FS_GREEN), GL_TRIANGLES, 3);
    return 0;
  }
  if (!strcmp(mode, "geometry")) {
    if (!version_at_least(3, 2)) { printf("gl.test.geometry=skip (context is GL %d.%d, needs 3.2)\n", ctx_major, ctx_minor); return 0; }
    const char *v = "#version 330 core";
    draw_test("geometry", with_version(v, "void main(){ gl_Position=vec4(0,0,0,1); }\n"), NULL, NULL,
              with_version(v, "layout(points) in; layout(triangle_strip,max_vertices=3) out;\n"
                              "void main(){ gl_Position=vec4(-1,-1,0,1); EmitVertex(); gl_Position=vec4(3,-1,0,1); EmitVertex();\n"
                              "gl_Position=vec4(-1,3,0,1); EmitVertex(); EndPrimitive(); }\n"),
              with_version(v, FS_GREEN), GL_POINTS, 1);
    return 0;
  }
  if (!strcmp(mode, "tess")) {
    if (!version_at_least(4, 0)) { printf("gl.test.tess=skip (context is GL %d.%d, needs 4.0)\n", ctx_major, ctx_minor); return 0; }
    const char *v = "#version 400 core";
    draw_test("tess", with_version(v, VS_TRI),
              with_version(v, "layout(vertices=3) out;\n"
                              "void main(){ gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;\n"
                              "if(gl_InvocationID==0){ gl_TessLevelOuter[0]=1.0; gl_TessLevelOuter[1]=1.0; gl_TessLevelOuter[2]=1.0; gl_TessLevelInner[0]=1.0; } }\n"),
              with_version(v, "layout(triangles,equal_spacing,cw) in;\n"
                              "void main(){ gl_Position=gl_TessCoord.x*gl_in[0].gl_Position+gl_TessCoord.y*gl_in[1].gl_Position+gl_TessCoord.z*gl_in[2].gl_Position; }\n"),
              NULL, with_version(v, FS_GREEN), GL_PATCHES, 3);
    return 0;
  }
  fprintf(stderr, "unknown mode %s\n", mode);
  return 2;
}
