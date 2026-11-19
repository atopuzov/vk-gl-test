// OpenGL 3.3 core feature sweep. Each test renders something small off-screen and checks pixels (or
// query results). Run one test per process: `gl_sweep list` prints the names, `gl_sweep [--native] <name>`
// runs one. Output: "gl.sweep.<name>=pass|fail|skip (details)". Uses the same glctx library as the app, so it
// also exercises the production context creation. Two backends:
//   (default)  Mesa Zink over a Metal-backed Vulkan driver, EGL surfaceless context. Needs
//              MESA_GL_VERSION_OVERRIDE there (they natively stop at GL 2.1, see docs/OBSERVATIONS.md).
//   --native   Apple's own OpenGL through SDL's GL API (a hidden window), for comparison.
#include <glad/gl.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "glctx/gl_context.h"
#include "glctx/sdl_gl_context.h"

namespace {

struct Result {
  bool pass;
  std::string detail;
};
struct Skip {
  std::string why;
};

std::string fmt(const char *f, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, f);
  std::vsnprintf(buf, sizeof buf, f, ap);
  va_end(ap);
  return buf;
}

// ---------- helpers ----------
GLuint make_shader(GLenum type, const std::string &body, const char *version = "330 core") {
  const std::string src = std::string("#version ") + version + "\n" + body;
  const char *p = src.c_str();
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &p, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("shader compile failed: ") + log);
  }
  return s;
}

GLuint make_program(const std::string &vs, const std::string &fs, const char *version = "330 core") {
  GLuint p = glCreateProgram();
  glAttachShader(p, make_shader(GL_VERTEX_SHADER, vs, version));
  glAttachShader(p, make_shader(GL_FRAGMENT_SHADER, fs, version));
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("program link failed: ") + log);
  }
  return p;
}

// A rectangle (uRect = x0,y0,x1,y1 in NDC) drawn as a 4-vertex triangle strip at depth uZ.
const char *VS_QUAD = R"(
uniform vec4 uRect; uniform float uZ;
void main() {
  vec2 c[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));
  gl_Position = vec4(mix(uRect.xy, uRect.zw, c[gl_VertexID]), uZ, 1.0);
}
)";
const char *FS_COLOR = "uniform vec4 uColor; out vec4 c; void main() { c = uColor; }\n";
// A triangle with explicit NDC corners.
const char *VS_TRI = "uniform vec2 uV[3]; void main() { gl_Position = vec4(uV[gl_VertexID], 0.0, 1.0); }\n";

struct Fbo {
  GLuint fbo = 0, color[2] = {0, 0}, depth = 0;
  int w = 0, h = 0;
};

// Colour attachments are textures (internal format `ifmt`); depth_kind: 0 none, 1 depth24, 2 depth24+stencil8.
Fbo make_fbo(int w, int h, int ncolor = 1, GLenum ifmt = GL_RGBA8, int depth_kind = 0, bool skip_if_incomplete = false) {
  Fbo f;
  f.w = w;
  f.h = h;
  glGenFramebuffers(1, &f.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, f.fbo);
  for (int i = 0; i < ncolor; i++) {
    glGenTextures(1, &f.color[i]);
    glBindTexture(GL_TEXTURE_2D, f.color[i]);
    const GLenum type = ifmt == GL_RGBA32F ? GL_FLOAT : GL_UNSIGNED_BYTE;
    if (skip_if_incomplete) while (glGetError() != GL_NO_ERROR) {}
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(ifmt), w, h, 0, GL_RGBA, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, f.color[i], 0);
  }
  if (depth_kind) {
    glGenRenderbuffers(1, &f.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, f.depth);
    glRenderbufferStorage(GL_RENDERBUFFER, depth_kind == 2 ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, depth_kind == 2 ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, f.depth);
  }
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    if (skip_if_incomplete) throw Skip{"render target format not supported (framebuffer incomplete)"};
    throw std::runtime_error("framebuffer incomplete");
  }
  glViewport(0, 0, w, h);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT | (depth_kind ? GL_DEPTH_BUFFER_BIT : 0) | (depth_kind == 2 ? GL_STENCIL_BUFFER_BIT : 0));
  return f;
}

struct Px {
  int r, g, b, a;
};
Px read_px(int x, int y) {
  unsigned char p[4] = {0};
  glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
  return {p[0], p[1], p[2], p[3]};
}
bool is(Px p, int r, int g, int b, int tol = 3) {
  return std::abs(p.r - r) <= tol && std::abs(p.g - g) <= tol && std::abs(p.b - b) <= tol;
}
std::string show(Px p) { return fmt("(%d,%d,%d)", p.r, p.g, p.b); }

void draw_rect(GLuint prog, float x0, float y0, float x1, float y1, float z, float r, float g, float b, float a = 1) {
  glUseProgram(prog);
  glUniform4f(glGetUniformLocation(prog, "uRect"), x0, y0, x1, y1);
  glUniform1f(glGetUniformLocation(prog, "uZ"), z);
  glUniform4f(glGetUniformLocation(prog, "uColor"), r, g, b, a);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
void draw_full(GLuint prog, float r, float g, float b, float a = 1, float z = 0) {
  draw_rect(prog, -1, -1, 1, 1, z, r, g, b, a);
}

GLuint texture_from(GLenum target, GLint ifmt, int w, int h, const void *data, GLenum format = GL_RGBA) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(target, t);
  glTexImage2D(target, 0, ifmt, w, h, 0, format, GL_UNSIGNED_BYTE, data);
  return t;
}


// ---------- availability checks (tests skip instead of failing when something is not offered) ----------
bool has_ext(const char *name) {
  GLint n = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &n);
  for (GLint i = 0; i < n; i++)
    if (!std::strcmp(reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i))), name)) return true;
  return false;
}
void require_ext(const char *name) {
  if (!has_ext(name)) throw Skip{std::string(name) + " is not offered by this driver"};
}
// Skips unless a 2D texture of this internal format can be created. `core_required` only changes the
// message: it says whether OpenGL 3.3 core mandates the format (so the absence is a driver gap).
void require_format(GLenum ifmt, GLenum format, GLenum type, bool core_required, const char *name) {
  while (glGetError() != GL_NO_ERROR) {}
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(ifmt), 4, 4, 0, format, type, nullptr);
  const GLenum e = glGetError();
  glDeleteTextures(1, &t);
  if (e != GL_NO_ERROR)
    throw Skip{fmt("%s texture format not supported (glGetError=0x%x)%s", name, e,
                   core_required ? " -- NOTE: GL 3.3 core requires this format" : "")};
}
void param_nearest_clamp(GLenum target) {
  glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
// Two quads in one vertex buffer (left strip x in [-1,-0.5], right strip x in [0.5,1]) for draw-call tests.
GLuint two_quads_vbo() {
  const float v[16] = {-1, -1, -0.5f, -1, -1, 1, -0.5f, 1, 0.5f, -1, 1, -1, 0.5f, 1, 1, 1};
  GLuint b;
  glGenBuffers(1, &b);
  glBindBuffer(GL_ARRAY_BUFFER, b);
  glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glEnableVertexAttribArray(0);
  return b;
}
const char *VS_POS = "layout(location=0) in vec2 aPos; void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";

// Program from an arbitrary list of (stage, source); `before_link` can set up transform feedback varyings.
GLuint make_program_stages(const std::vector<std::pair<GLenum, std::string>> &stages, const char *version,
                           const std::function<void(GLuint)> &before_link = nullptr) {
  GLuint p = glCreateProgram();
  for (const auto &st : stages) glAttachShader(p, make_shader(st.first, st.second, version));
  if (before_link) before_link(p);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("program link failed: ") + log);
  }
  return p;
}

// ---------- tests ----------
using Test = std::function<Result()>;
std::vector<std::pair<std::string, Test>> &tests() {
  static std::vector<std::pair<std::string, Test>> t;
  return t;
}

Result t_tex_mip_manual() {
  make_fbo(64, 64);
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  unsigned char l0[4 * 4 * 4], l1[2 * 2 * 4], l2[4];
  for (int i = 0; i < 16; i++) { l0[i*4] = 255; l0[i*4+1] = 0; l0[i*4+2] = 0; l0[i*4+3] = 255; }       // red
  for (int i = 0; i < 4; i++) { l1[i*4] = 0; l1[i*4+1] = 255; l1[i*4+2] = 0; l1[i*4+3] = 255; }        // green
  l2[0] = 0; l2[1] = 0; l2[2] = 255; l2[3] = 255;                                                        // blue
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, l0);
  glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, l1);
  glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, l2);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = textureLod(t, vec2(0.5), 1.0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "sampled mip level 1 of a hand-built chain, got " + show(px) + ", expected green (0,255,0)"};
}

Result t_tex_genmip() {
  make_fbo(64, 64);
  unsigned char d[8 * 8 * 4];
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      unsigned char *q = d + (y * 8 + x) * 4;
      q[0] = x < 4 ? 255 : 0; q[1] = 0; q[2] = x < 4 ? 0 : 255; q[3] = 255;
    }
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_RGBA8, 8, 8, d);
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = textureLod(t, vec2(0.5), 3.0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 128, 0, 128, 6), "glGenerateMipmap, 1x1 level of a red|blue image, got " + show(px) + ", expected about (128,0,128)"};
}

Result t_tex_srgb() {
  make_fbo(64, 64);
  require_format(GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, true, "SRGB8_ALPHA8");
  unsigned char d[4] = {128, 128, 128, 255};
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_SRGB8_ALPHA8, 1, 1, d);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 55, 55, 55, 3), "sRGB 128 sampled to a linear target, got " + show(px) + ", expected about (55,55,55)"};
}

Result t_tex_array() {
  make_fbo(64, 64);
  unsigned char d[8] = {255, 0, 0, 255, 0, 255, 0, 255};  // layer 0 red, layer 1 green
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  GLuint p = make_program(VS_QUAD, "uniform sampler2DArray t; out vec4 c; void main(){ c = texelFetch(t, ivec3(0,0,1), 0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "2D texture array layer 1, got " + show(px) + ", expected green"};
}

Result t_ubo() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, "layout(std140) uniform B { vec4 color; }; out vec4 c; void main(){ c = color; }\n");
  glUniformBlockBinding(p, glGetUniformBlockIndex(p, "B"), 0);
  float data[4] = {0, 1, 0, 1};
  GLuint buf;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_UNIFORM_BUFFER, buf);
  glBufferData(GL_UNIFORM_BUFFER, sizeof data, data, GL_STATIC_DRAW);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, buf);
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "std140 uniform block, got " + show(px) + ", expected green"};
}

Result t_instancing() {
  make_fbo(64, 64);
  GLuint p = make_program(
      "flat out int vInst;\n"
      "void main() { vec2 c[4] = vec2[4](vec2(0,-1), vec2(1,-1), vec2(0,1), vec2(1,1));\n"
      "  vec2 q = c[gl_VertexID]; q.x += float(gl_InstanceID) - 1.0; vInst = gl_InstanceID;\n"
      "  gl_Position = vec4(q, 0.0, 1.0); }\n",
      "flat in int vInst; out vec4 c; void main() { c = vInst == 0 ? vec4(1,0,0,1) : vec4(0,1,0,1); }\n");
  glUseProgram(p);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 2);
  Px a = read_px(16, 32), b = read_px(48, 32);
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0),
          "2 instances via gl_InstanceID, left " + show(a) + " (want red), right " + show(b) + " (want green)"};
}

Result t_mrt() {
  Fbo f = make_fbo(64, 64, 2);
  GLuint p = make_program(VS_QUAD, "layout(location=0) out vec4 a; layout(location=1) out vec4 b;\n"
                                   "void main(){ a = vec4(1,0,0,1); b = vec4(0,1,0,1); }\n");
  const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
  glDrawBuffers(2, bufs);
  draw_full(p, 0, 0, 0);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  Px a = read_px(32, 32);
  glReadBuffer(GL_COLOR_ATTACHMENT1);
  Px b = read_px(32, 32);
  (void)f;
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0),
          "2 render targets, #0 " + show(a) + " (want red), #1 " + show(b) + " (want green)"};
}

Result t_blend() {
  make_fbo(64, 64);
  glClearColor(0, 0, 1, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  draw_full(p, 1, 0, 0, 0.5f);
  Px px = read_px(32, 32);
  return {is(px, 128, 0, 128, 4), "50% red over blue, got " + show(px) + ", expected about (128,0,128)"};
}

Result t_depth_test() {
  make_fbo(64, 64, 1, GL_RGBA8, 1);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  draw_full(p, 1, 0, 0, 1, 0.5f);    // far, red
  draw_full(p, 0, 1, 0, 1, -0.5f);   // near, green
  draw_full(p, 0, 0, 1, 1, 0.0f);    // between, blue: must lose to green
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "three overlapping depths (red far, green near, blue between), got " + show(px) + ", expected green"};
}

Result t_depth_clamp() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glDisable(GL_DEPTH_CLAMP);
  draw_full(p, 0, 1, 0, 1, -2.0f);  // beyond the near plane: must be clipped
  Px without = read_px(32, 32);
  glEnable(GL_DEPTH_CLAMP);
  draw_full(p, 0, 1, 0, 1, -2.0f);  // with clamping it must be drawn
  Px with = read_px(32, 32);
  return {is(without, 0, 0, 0) && is(with, 0, 255, 0),
          "geometry beyond the near plane: clamp off " + show(without) + " (want black), clamp on " + show(with) + " (want green)"};
}

Result t_blit_scale() {
  Fbo a = make_fbo(64, 64);
  glClearColor(1, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(32, 0, 32, 64);
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glDisable(GL_SCISSOR_TEST);
  Fbo b = make_fbo(128, 128);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, a.fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, b.fbo);
  glBlitFramebuffer(0, 0, 64, 64, 0, 0, 128, 128, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, b.fbo);
  Px l = read_px(32, 64), r = read_px(96, 64);
  return {is(l, 255, 0, 0) && is(r, 0, 255, 0),
          "2x upscaling blit, left " + show(l) + " (want red), right " + show(r) + " (want green)"};
}

Result t_msaa_resolve() {
  GLint maxs = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &maxs);
  Fbo single = make_fbo(64, 64);
  GLuint fbo, rb;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenRenderbuffers(1, &rb);
  glBindRenderbuffer(GL_RENDERBUFFER, rb);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, 64, 64);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    return {false, fmt("4x multisampled framebuffer incomplete (GL_MAX_SAMPLES=%d)", maxs)};
  glViewport(0, 0, 64, 64);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  GLuint p = make_program(VS_TRI, FS_COLOR);
  glUseProgram(p);
  const float v[6] = {-1, -1, 1, -1, -1, 1};  // hypotenuse is the line x + y = 0
  glUniform2fv(glGetUniformLocation(p, "uV"), 3, v);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, single.fbo);
  glBlitFramebuffer(0, 0, 64, 64, 0, 0, 64, 64, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, single.fbo);
  Px in = read_px(10, 10), out = read_px(50, 50), edge = read_px(31, 32);
  const bool partial = edge.g > 30 && edge.g < 225;
  return {is(in, 0, 255, 0) && is(out, 0, 0, 0) && partial,
          fmt("4x MSAA + resolve, inside (%d,%d,%d) want green, outside (%d,%d,%d) want black, edge pixel green=%d want partial (30..225); GL_MAX_SAMPLES=%d",
              in.r, in.g, in.b, out.r, out.g, out.b, edge.g, maxs)};
}

Result t_float_target() {
  Fbo f = make_fbo(8, 8, 1, GL_RGBA32F, 0, true);
  glClearColor(0.125f, 0.25f, 0.5f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  float px[4] = {0};
  glReadPixels(4, 4, 1, 1, GL_RGBA, GL_FLOAT, px);
  (void)f;
  const bool ok = std::fabs(px[0] - 0.125f) < 1e-6f && std::fabs(px[1] - 0.25f) < 1e-6f && std::fabs(px[2] - 0.5f) < 1e-6f;
  return {ok, fmt("RGBA32F target, got (%g,%g,%g), expected (0.125,0.25,0.5)", px[0], px[1], px[2])};
}

Result t_occlusion_query() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  GLuint q[2];
  glGenQueries(2, q);
  glBeginQuery(GL_SAMPLES_PASSED, q[0]);
  draw_full(p, 0, 1, 0);
  glEndQuery(GL_SAMPLES_PASSED);
  glBeginQuery(GL_SAMPLES_PASSED, q[1]);
  glEndQuery(GL_SAMPLES_PASSED);
  GLuint a = 0, b = 99;
  glGetQueryObjectuiv(q[0], GL_QUERY_RESULT, &a);
  glGetQueryObjectuiv(q[1], GL_QUERY_RESULT, &b);
  return {a > 0 && b == 0, fmt("GL_SAMPLES_PASSED: drawn %u (want >0, 4096 expected), empty %u (want 0)", a, b)};
}

Result t_fence_sync() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  draw_full(p, 0, 1, 0);
  GLsync s = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  GLenum w = glClientWaitSync(s, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
  glDeleteSync(s);
  return {w == GL_ALREADY_SIGNALED || w == GL_CONDITION_SATISFIED,
          fmt("glClientWaitSync returned 0x%x (want ALREADY_SIGNALED 0x%x or CONDITION_SATISFIED 0x%x)", w,
              GL_ALREADY_SIGNALED, GL_CONDITION_SATISFIED)};
}

Result t_map_buffer() {
  GLuint buf;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  glBufferData(GL_ARRAY_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);
  auto *w = static_cast<float *>(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_WRITE_BIT));
  if (!w) return {false, "glMapBufferRange(write) returned null"};
  for (int i = 0; i < 4; i++) w[i] = static_cast<float>(i + 1);
  glUnmapBuffer(GL_ARRAY_BUFFER);
  auto *r = static_cast<const float *>(glMapBufferRange(GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT));
  if (!r) return {false, "glMapBufferRange(read) returned null"};
  const bool ok = r[0] == 1 && r[1] == 2 && r[2] == 3 && r[3] == 4;
  const std::string got = fmt("%g,%g,%g,%g", r[0], r[1], r[2], r[3]);
  glUnmapBuffer(GL_ARRAY_BUFFER);
  return {ok, "mapped write then read back: " + got + ", expected 1,2,3,4"};
}

Result t_wireframe() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_TRI, FS_COLOR);
  glUseProgram(p);
  const float v[6] = {-0.8f, -0.8f, 0.8f, -0.8f, 0.0f, 0.8f};
  glUniform2fv(glGetUniformLocation(p, "uV"), 3, v);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  Px centre = read_px(32, 32);
  bool edge = false;
  for (int y = 4; y <= 9 && !edge; y++) edge = read_px(32, y).g > 128;  // bottom edge is near row 6
  return {is(centre, 0, 0, 0) && edge, "GL_LINE polygon mode: centre " + show(centre) + " (want black, unfilled), bottom edge drawn: " + (edge ? "yes" : "no")};
}

Result t_stencil() {
  make_fbo(64, 64, 1, GL_RGBA8, 2);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glEnable(GL_STENCIL_TEST);
  glStencilFunc(GL_ALWAYS, 1, 0xFF);
  glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  draw_rect(p, -1, -1, 0, 1, 0, 1, 1, 1);  // mark the left half
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glStencilFunc(GL_EQUAL, 1, 0xFF);
  glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
  draw_full(p, 0, 1, 0);
  Px l = read_px(16, 32), r = read_px(48, 32);
  return {is(l, 0, 255, 0) && is(r, 0, 0, 0), "stencil mask on the left half, left " + show(l) + " (want green), right " + show(r) + " (want black)"};
}

Result t_scissor() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, 32, 64);
  draw_full(p, 0, 1, 0);
  Px l = read_px(16, 32), r = read_px(48, 32);
  return {is(l, 0, 255, 0) && is(r, 0, 0, 0), "scissor to the left half, left " + show(l) + " (want green), right " + show(r) + " (want black)"};
}


// ===== textures: targets, formats, sampler state =====
Result t_tex_cube() {
  make_fbo(64, 64);
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_CUBE_MAP, tex);
  const unsigned char col[6][4] = {{255,0,0,255}, {0,255,255,255}, {0,255,0,255}, {255,0,255,255}, {0,0,255,255}, {255,255,0,255}};
  for (int i = 0; i < 6; i++)
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, col[i]);
  param_nearest_clamp(GL_TEXTURE_CUBE_MAP);
  GLuint p = make_program(VS_QUAD, "uniform samplerCube t; uniform vec3 uDir; out vec4 c; void main(){ c = texture(t, uDir); }\n");
  const float dir[6][3] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
  std::string bad;
  for (int i = 0; i < 6; i++) {
    glUseProgram(p);
    glUniform3f(glGetUniformLocation(p, "uDir"), dir[i][0], dir[i][1], dir[i][2]);
    draw_full(p, 0, 0, 0);
    Px px = read_px(32, 32);
    if (!is(px, col[i][0], col[i][1], col[i][2])) bad += fmt(" face%d=%s", i, show(px).c_str());
  }
  return {bad.empty(), bad.empty() ? "all 6 cube faces sampled by direction" : "wrong faces:" + bad};
}

Result t_tex_3d() {
  make_fbo(64, 64);
  unsigned char d[2 * 2 * 2 * 4];
  for (int i = 0; i < 8; i++) { d[i*4] = i < 4 ? 255 : 0; d[i*4+1] = i < 4 ? 0 : 255; d[i*4+2] = 0; d[i*4+3] = 255; }
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_3D, tex);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 2, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
  param_nearest_clamp(GL_TEXTURE_3D);
  GLuint p = make_program(VS_QUAD, "uniform sampler3D t; uniform int uSlice; out vec4 c; void main(){ c = texelFetch(t, ivec3(1,1,uSlice), 0); }\n");
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p, "uSlice"), 0);
  draw_full(p, 0, 0, 0);
  Px a = read_px(32, 32);
  glUniform1i(glGetUniformLocation(p, "uSlice"), 1);
  draw_full(p, 0, 0, 0);
  Px b = read_px(32, 32);
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0), "3D texture slices, 0 " + show(a) + " (want red), 1 " + show(b) + " (want green)"};
}

Result t_tex_buffer() {
  make_fbo(64, 64);
  const unsigned char d[4] = {0, 255, 0, 255};
  GLuint buf, tex;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_TEXTURE_BUFFER, buf);
  glBufferData(GL_TEXTURE_BUFFER, sizeof d, d, GL_STATIC_DRAW);
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_BUFFER, tex);
  glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA8, buf);
  GLuint p = make_program(VS_QUAD, "uniform samplerBuffer t; out vec4 c; void main(){ c = texelFetch(t, 0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "texture buffer object, got " + show(px) + ", expected green"};
}

Result t_sampler_objects() {
  make_fbo(64, 64);
  const unsigned char d[8] = {255, 0, 0, 255, 0, 0, 255, 255};  // red | blue
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_RGBA8, 2, 1, d);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);  // the texture itself says LINEAR
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  (void)tex;
  GLuint smp;
  glGenSamplers(1, &smp);
  glSamplerParameteri(smp, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glSamplerParameteri(smp, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glSamplerParameteri(smp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(smp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.45, 0.5)); }\n");
  glBindSampler(0, smp);
  draw_full(p, 0, 0, 0);
  Px withSampler = read_px(32, 32);
  glBindSampler(0, 0);
  draw_full(p, 0, 0, 0);
  Px without = read_px(32, 32);
  const bool pure = withSampler.r > 250 && withSampler.b < 5;
  const bool mixed = without.r > 30 && without.b > 30;
  return {pure && mixed, "sampler NEAREST overrides texture LINEAR: with sampler " + show(withSampler) + " (want pure red), without " + show(without) + " (want a red/blue mix)"};
}

Result t_tex_swizzle() {
  make_fbo(64, 64);
  require_format(GL_R8, GL_RED, GL_UNSIGNED_BYTE, true, "R8");
  const unsigned char d[1] = {255};
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_R8, 1, 1, d, GL_RED);
  param_nearest_clamp(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_ZERO);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_ZERO);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "R8 texture swizzled (0,R,0,1), got " + show(px) + ", expected green"};
}

Result t_tex_int() {
  make_fbo(64, 64);
  require_format(GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE, true, "R8UI");
  const unsigned char d[1] = {200};
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_R8UI, 1, 1, d, GL_RED_INTEGER);
  param_nearest_clamp(GL_TEXTURE_2D);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform usampler2D t; out vec4 c; void main(){ c = vec4(float(texelFetch(t, ivec2(0), 0).r) / 255.0, 0, 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 200, 0, 0, 2), "R8UI integer texture value 200, got " + show(px) + ", expected (200,0,0)"};
}

Result t_tex_rg8() {
  make_fbo(64, 64);
  require_format(GL_RG8, GL_RG, GL_UNSIGNED_BYTE, true, "RG8");
  const unsigned char d[2] = {255, 128};
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_RG8, 1, 1, d, GL_RG);
  param_nearest_clamp(GL_TEXTURE_2D);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).rg, 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 128, 0, 2), "RG8 texture, got " + show(px) + ", expected (255,128,0)"};
}

Result t_tex_r16f() {
  make_fbo(64, 64);
  require_format(GL_R16F, GL_RED, GL_FLOAT, true, "R16F");
  const float v = 0.5f;
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, &v);
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).r, 0, 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 128, 0, 0, 2), "R16F half-float texture 0.5, got " + show(px) + ", expected about (128,0,0)"};
}

Result t_tex_rgb10a2() {
  make_fbo(64, 64);
  require_format(GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, true, "RGB10_A2");
  const unsigned int v = (3u << 30) | (512u << 10) | 1023u;  // a=3, b=0, g=512, r=1023
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB10_A2, 1, 1, 0, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, &v);
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).rgb, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 128, 0, 2), "RGB10_A2 texture, got " + show(px) + ", expected about (255,128,0)"};
}

Result t_tex_depth_shadow() {
  make_fbo(64, 64);
  require_format(GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, true, "DEPTH_COMPONENT32F");
  const float depth = 0.5f;
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, 1, 1, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
  param_nearest_clamp(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
  GLuint p = make_program(VS_QUAD, "uniform sampler2DShadow t; out vec4 c;\n"
                                   "void main(){ c = vec4(texture(t, vec3(0.5, 0.5, 0.3)), texture(t, vec3(0.5, 0.5, 0.7)), 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 0, 0), "depth texture compare, ref 0.3 vs 0.5 -> lit, ref 0.7 -> shadowed: got " + show(px) + ", expected (255,0,0)"};
}

Result t_wrap_modes() {
  make_fbo(64, 64);
  const unsigned char d[16] = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255};  // R G B Y
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_RGBA8, 4, 1, d);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(1.6, 0.5)); }\n");
  struct { GLenum mode; const char *name; int r, g, b; } cases[3] = {
      {GL_REPEAT, "repeat", 0, 0, 255}, {GL_CLAMP_TO_EDGE, "clamp", 255, 255, 0}, {GL_MIRRORED_REPEAT, "mirror", 0, 255, 0}};
  std::string bad, got;
  for (auto &c : cases) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(c.mode));
    draw_full(p, 0, 0, 0);
    Px px = read_px(32, 32);
    got += fmt(" %s=%s", c.name, show(px).c_str());
    if (!is(px, c.r, c.g, c.b)) bad += std::string(" ") + c.name;
  }
  return {bad.empty(), "u=1.6 on a 4-texel strip (R,G,B,Y):" + got + (bad.empty() ? "" : "; wrong:" + bad)};
}

Result t_border_clamp() {
  make_fbo(64, 64);
  const unsigned char d[4] = {255, 0, 0, 255};
  GLuint tex = texture_from(GL_TEXTURE_2D, GL_RGBA8, 1, 1, d);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
  const float border[4] = {0, 1, 0, 1};
  glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
  (void)tex;
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(2.0, 0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "GL_CLAMP_TO_BORDER with a custom green border colour, got " + show(px) + ", expected green (needs VK_EXT_custom_border_color)"};
}

Result t_tex_s3tc() {
  make_fbo(64, 64);
  require_ext("GL_EXT_texture_compression_s3tc");
  while (glGetError() != GL_NO_ERROR) {}
  const unsigned char block[8] = {0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};  // BC1/DXT1 solid red
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x83F0 /* COMPRESSED_RGB_S3TC_DXT1_EXT */, 4, 4, 0, 8, block);
  const GLenum e = glGetError();
  if (e != GL_NO_ERROR) throw Skip{fmt("DXT1 upload rejected (glGetError=0x%x)", e)};
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 0, 0, 8), "S3TC/BC1 solid red block, got " + show(px) + ", expected red"};
}

Result t_tex_rgtc() {
  make_fbo(64, 64);
  while (glGetError() != GL_NO_ERROR) {}
  const unsigned char block[8] = {0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};  // BC4: red0=255, all indices 0
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RED_RGTC1, 4, 4, 0, 8, block);
  const GLenum e = glGetError();
  if (e != GL_NO_ERROR) throw Skip{fmt("RGTC1 (BC4) upload rejected (glGetError=0x%x) -- NOTE: GL 3.3 core requires RGTC", e)};
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).r, 0, 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 0, 0, 4), "RGTC1/BC4 block with red0=255, got " + show(px) + ", expected red"};
}

// Cube map with 8x8 solid faces; the probe direction (1, 0.99, 0) is inside the +X face (red), 0.5% of the way
// to the +Y edge, i.e. well within half a texel: a seamless filter must pull in +Y (green), a clamped one stays red.
GLuint cube_for_seamless_tests() {
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_CUBE_MAP, tex);
  const unsigned char col[6][4] = {{255,0,0,255}, {0,255,255,255}, {0,255,0,255}, {255,0,255,255}, {0,0,255,255}, {255,255,0,255}};
  unsigned char face[8 * 8 * 4];
  for (int i = 0; i < 6; i++) {
    for (int t = 0; t < 64; t++) std::memcpy(face + t * 4, col[i], 4);
    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, face);
  }
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return make_program(VS_QUAD, "uniform samplerCube t; out vec4 c; void main(){ c = texture(t, vec3(1.0, 0.99, 0.0)); }\n");
}

Result t_cube_seamless() {
  make_fbo(64, 64);
  GLuint p = cube_for_seamless_tests();
  glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);  // enabled once, before the first draw (the usual application pattern)
  draw_full(p, 0, 0, 0);
  Px on = read_px(32, 32);
  return {on.r > 30 && on.g > 30, "seamless enabled before drawing, sample 0.5% from the +X/+Y edge: " + show(on) + " (want a red/green mix)"};
}

Result t_cube_seamless_toggle() {
  make_fbo(64, 64);
  GLuint p = cube_for_seamless_tests();
  glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
  draw_full(p, 0, 0, 0);
  Px off = read_px(32, 32);
  glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);  // flipped on after a draw with the same texture
  draw_full(p, 0, 0, 0);
  Px on = read_px(32, 32);
  return {on.r > 30 && on.g > 30 && off.g < 5,
          "toggling seamless between draws: off " + show(off) + " (want pure red), then on " + show(on) + " (want a red/green mix)"};
}

// ===== vertex input and draw calls =====
Result t_attrib_int() {
  make_fbo(64, 64);
  const unsigned char v[4] = {200, 200, 200, 200};
  GLuint buf;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW);
  glVertexAttribIPointer(0, 1, GL_UNSIGNED_BYTE, 1, nullptr);
  glEnableVertexAttribArray(0);
  GLuint p = make_program(
      "layout(location=0) in uint aV; flat out uint vV;\n"
      "void main() { vec2 c[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));\n"
      "  vV = aV; gl_Position = vec4(mix(vec2(-1), vec2(1), c[gl_VertexID]), 0.0, 1.0); }\n",
      "flat in uint vV; out vec4 c; void main() { c = vec4(float(vV) / 255.0, 0, 0, 1); }\n");
  glUseProgram(p);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisableVertexAttribArray(0);
  Px px = read_px(32, 32);
  return {is(px, 200, 0, 0, 2), "glVertexAttribIPointer with uint8 value 200, got " + show(px) + ", expected (200,0,0)"};
}

Result t_attrib_divisor() {
  make_fbo(64, 64);
  const float cols[6] = {1, 0, 0, 0, 1, 0};  // instance 0 red, instance 1 green
  GLuint buf;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof cols, cols, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribDivisor(0, 1);
  GLuint p = make_program(
      "layout(location=0) in vec3 aCol; out vec3 vCol;\n"
      "void main() { vec2 c[4] = vec2[4](vec2(0,-1), vec2(1,-1), vec2(0,1), vec2(1,1));\n"
      "  vec2 q = c[gl_VertexID]; q.x += float(gl_InstanceID) - 1.0; vCol = aCol; gl_Position = vec4(q, 0.0, 1.0); }\n",
      "in vec3 vCol; out vec4 c; void main() { c = vec4(vCol, 1); }\n");
  glUseProgram(p);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 2);
  glVertexAttribDivisor(0, 0);
  glDisableVertexAttribArray(0);
  Px a = read_px(16, 32), b = read_px(48, 32);
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0), "per-instance attribute (divisor 1), left " + show(a) + " (want red), right " + show(b) + " (want green)"};
}

Result t_primitive_restart() {
  make_fbo(64, 64);
  two_quads_vbo();
  const unsigned short idx[9] = {0, 1, 2, 3, 0xFFFF, 4, 5, 6, 7};
  GLuint ebo;
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);
  glEnable(GL_PRIMITIVE_RESTART);
  glPrimitiveRestartIndex(0xFFFF);
  GLuint p = make_program(VS_POS, FS_COLOR);
  glUseProgram(p);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glDrawElements(GL_TRIANGLE_STRIP, 9, GL_UNSIGNED_SHORT, nullptr);
  Px l = read_px(4, 32), m = read_px(32, 32), r = read_px(60, 32);
  return {is(l, 0, 255, 0) && is(m, 0, 0, 0) && is(r, 0, 255, 0),
          "two strips split by a restart index, left " + show(l) + " (green), middle " + show(m) + " (black), right " + show(r) + " (green)"};
}

Result t_draw_base_vertex() {
  make_fbo(64, 64);
  two_quads_vbo();
  const unsigned short idx[4] = {0, 1, 2, 3};
  GLuint ebo;
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);
  GLuint p = make_program(VS_POS, FS_COLOR);
  glUseProgram(p);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glDrawElementsBaseVertex(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, nullptr, 4);  // indices 0..3 + base 4 = the right quad
  Px l = read_px(8, 32), r = read_px(56, 32);
  return {is(l, 0, 0, 0) && is(r, 0, 255, 0), "glDrawElementsBaseVertex(base 4), left " + show(l) + " (black), right " + show(r) + " (green)"};
}

Result t_multi_draw() {
  make_fbo(64, 64);
  two_quads_vbo();
  GLuint p = make_program(VS_POS, FS_COLOR);
  glUseProgram(p);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  const GLint first[2] = {0, 4};
  const GLsizei count[2] = {4, 4};
  glMultiDrawArrays(GL_TRIANGLE_STRIP, first, count, 2);
  Px l = read_px(8, 32), m = read_px(32, 32), r = read_px(56, 32);
  return {is(l, 0, 255, 0) && is(m, 0, 0, 0) && is(r, 0, 255, 0),
          "glMultiDrawArrays with 2 ranges, left " + show(l) + " (green), middle " + show(m) + " (black), right " + show(r) + " (green)"};
}

Result t_point_sprite() {
  make_fbo(64, 64);
  GLuint p = make_program("void main() { gl_Position = vec4(0, 0, 0, 1); gl_PointSize = 16.0; }\n", FS_COLOR);
  glEnable(GL_PROGRAM_POINT_SIZE);
  glUseProgram(p);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glDrawArrays(GL_POINTS, 0, 1);
  Px in = read_px(36, 32), out = read_px(45, 32);
  return {is(in, 0, 255, 0) && is(out, 0, 0, 0), "gl_PointSize = 16, inside " + show(in) + " (green), outside " + show(out) + " (black)"};
}

// ===== shading and fixed-function state =====
Result t_dual_source_blend() {
  make_fbo(64, 64);
  glClearColor(0, 0, 1, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  GLuint p = make_program(VS_QUAD,
      "layout(location=0, index=0) out vec4 c0; layout(location=0, index=1) out vec4 c1;\n"
      "void main() { c0 = vec4(0, 1, 0, 1); c1 = vec4(0.5); }\n");
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_SRC1_COLOR);  // result = src0 + dst * src1
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 128, 4), "dual-source blend (one, src1_color) over blue, got " + show(px) + ", expected about (0,255,128)"};
}

Result t_frag_depth() {
  make_fbo(64, 64, 1, GL_RGBA8, 1);
  GLuint plain = make_program(VS_QUAD, FS_COLOR);
  GLuint writes = make_program(VS_QUAD, "uniform vec4 uColor; out vec4 c; void main() { c = uColor; gl_FragDepth = 0.9; }\n");
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  draw_full(plain, 0, 1, 0, 1, 0.0f);    // green at depth 0.5
  draw_full(writes, 1, 0, 0, 1, -0.9f);  // red, geometry is near but gl_FragDepth moves it to 0.9 -> must lose
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "gl_FragDepth override pushes a near fragment behind, got " + show(px) + ", expected green (red means gl_FragDepth was ignored)"};
}

Result t_discard() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, "uniform vec4 uColor; out vec4 c; void main() { if (gl_FragCoord.x < 32.0) discard; c = uColor; }\n");
  draw_full(p, 0, 1, 0);
  Px l = read_px(16, 32), r = read_px(48, 32);
  return {is(l, 0, 0, 0) && is(r, 0, 255, 0), "discard on the left half, left " + show(l) + " (black), right " + show(r) + " (green)"};
}

Result t_clip_distance() {
  make_fbo(64, 64);
  GLuint p = make_program(
      "void main() { vec2 c[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));\n"
      "  vec4 pos = vec4(mix(vec2(-1), vec2(1), c[gl_VertexID]), 0.0, 1.0);\n"
      "  gl_ClipDistance[0] = pos.x; gl_Position = pos; }\n",
      FS_COLOR);
  glEnable(GL_CLIP_DISTANCE0);
  glUseProgram(p);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  Px l = read_px(16, 32), r = read_px(48, 32);
  return {is(l, 0, 0, 0) && is(r, 0, 255, 0), "gl_ClipDistance clips x<0, left " + show(l) + " (black), right " + show(r) + " (green)"};
}

Result t_flat_provoking() {
  make_fbo(64, 64);
  GLuint p = make_program(
      "uniform vec2 uV[3]; uniform vec3 uCol[3]; flat out vec3 vC;\n"
      "void main() { vC = uCol[gl_VertexID]; gl_Position = vec4(uV[gl_VertexID], 0.0, 1.0); }\n",
      "flat in vec3 vC; out vec4 c; void main() { c = vec4(vC, 1); }\n");
  glUseProgram(p);
  const float v[6] = {-1, -1, 3, -1, -1, 3};
  const float col[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // red, green, blue
  glUniform2fv(glGetUniformLocation(p, "uV"), 3, v);
  glUniform3fv(glGetUniformLocation(p, "uCol"), 3, col);
  glProvokingVertex(GL_LAST_VERTEX_CONVENTION);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  Px last = read_px(32, 32);
  glClear(GL_COLOR_BUFFER_BIT);
  glProvokingVertex(GL_FIRST_VERTEX_CONVENTION);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  Px first = read_px(32, 32);
  glProvokingVertex(GL_LAST_VERTEX_CONVENTION);
  return {is(last, 0, 0, 255) && is(first, 255, 0, 0),
          "flat varying, last-vertex convention " + show(last) + " (want blue), first-vertex " + show(first) + " (want red)"};
}

Result t_derivatives() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, "out vec4 c; void main() { c = vec4(fwidth(gl_FragCoord.x), fwidth(gl_FragCoord.y), 0, 1); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 255, 0, 3), "fwidth(gl_FragCoord) per axis, got " + show(px) + ", expected (255,255,0), i.e. 1.0 per pixel"};
}

Result t_uniform_struct_array() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD,
      "struct S { vec4 a; float b; }; uniform S s; uniform vec4 arr[3]; out vec4 c;\n"
      "void main() { c = vec4(s.a.r, arr[1].g, s.b * arr[2].b, 1); }\n");
  glUseProgram(p);
  const GLint la = glGetUniformLocation(p, "s.a"), lb = glGetUniformLocation(p, "s.b"), larr = glGetUniformLocation(p, "arr[0]");
  if (la < 0 || lb < 0 || larr < 0) return {false, fmt("uniform lookup failed: s.a=%d s.b=%d arr[0]=%d", la, lb, larr)};
  glUniform4f(la, 1, 0, 0, 0);
  glUniform1f(lb, 0.5f);
  const float arr[12] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};  // arr[1].g = 1, arr[2].b = 1
  glUniform4fv(larr, 3, arr);
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 255, 128, 3), "struct member + array uniforms, got " + show(px) + ", expected about (255,255,128)"};
}

Result t_logic_op() {
  make_fbo(64, 64);
  glClearColor(1, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  glEnable(GL_COLOR_LOGIC_OP);
  glLogicOp(GL_XOR);
  draw_full(p, 1, 1, 0);  // (255,255,0) xor (255,0,0) = (0,255,0)
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "GL_XOR logic op, got " + show(px) + ", expected green (needs the Vulkan logicOp feature)"};
}

Result t_framebuffer_srgb() {
  require_format(GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, true, "SRGB8_ALPHA8");
  Px results[2];
  for (int pass = 0; pass < 2; pass++) {
    Fbo src = make_fbo(8, 8, 1, GL_SRGB8_ALPHA8, 0, true);
    GLuint p = make_program(VS_QUAD, FS_COLOR);
    if (pass == 0) glEnable(GL_FRAMEBUFFER_SRGB); else glDisable(GL_FRAMEBUFFER_SRGB);
    draw_full(p, 0.2158f, 0.2158f, 0.2158f);  // linear value that encodes to sRGB 128
    glDisable(GL_FRAMEBUFFER_SRGB);
    // decode the stored value by sampling it as an sRGB texture into a plain RGBA8 target
    make_fbo(8, 8);
    glBindTexture(GL_TEXTURE_2D, src.color[0]);
    GLuint q = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
    draw_full(q, 0, 0, 0);
    results[pass] = read_px(4, 4);
  }
  return {is(results[0], 55, 55, 55, 4) && results[1].r < 20,
          "linear 0.2158 written to an sRGB target, decoded back: FRAMEBUFFER_SRGB on " + show(results[0]) + " (want about 55), off " + show(results[1]) + " (want < 20)"};
}

// ===== buffers and queries =====
Result t_buffer_copy() {
  const float src[4] = {1, 2, 3, 4};
  GLuint a, b;
  glGenBuffers(1, &a);
  glGenBuffers(1, &b);
  glBindBuffer(GL_COPY_READ_BUFFER, a);
  glBufferData(GL_COPY_READ_BUFFER, sizeof src, src, GL_STATIC_DRAW);
  glBindBuffer(GL_COPY_WRITE_BUFFER, b);
  glBufferData(GL_COPY_WRITE_BUFFER, sizeof src, nullptr, GL_STATIC_DRAW);
  glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, sizeof src);
  float out[4] = {0};
  glGetBufferSubData(GL_COPY_WRITE_BUFFER, 0, sizeof out, out);
  const bool ok = out[0] == 1 && out[1] == 2 && out[2] == 3 && out[3] == 4;
  return {ok, fmt("glCopyBufferSubData, got %g,%g,%g,%g, expected 1,2,3,4", out[0], out[1], out[2], out[3])};
}

Result t_pbo_readback() {
  make_fbo(64, 64);
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  GLuint pbo;
  glGenBuffers(1, &pbo);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
  glBufferData(GL_PIXEL_PACK_BUFFER, 64 * 64 * 4, nullptr, GL_STREAM_READ);
  glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  const auto *m = static_cast<const unsigned char *>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 64 * 64 * 4, GL_MAP_READ_BIT));
  if (!m) { glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); return {false, "mapping the pixel pack buffer returned null"}; }
  const int o = (32 * 64 + 32) * 4;
  Px px = {m[o], m[o + 1], m[o + 2], m[o + 3]};
  glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  return {is(px, 0, 255, 0), "glReadPixels into a pixel pack buffer, got " + show(px) + ", expected green"};
}

Result t_any_samples_passed() {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  GLuint q[2];
  glGenQueries(2, q);
  glBeginQuery(GL_ANY_SAMPLES_PASSED, q[0]);
  draw_full(p, 0, 1, 0);
  glEndQuery(GL_ANY_SAMPLES_PASSED);
  glBeginQuery(GL_ANY_SAMPLES_PASSED, q[1]);
  glEndQuery(GL_ANY_SAMPLES_PASSED);
  GLuint a = 9, b = 9;
  glGetQueryObjectuiv(q[0], GL_QUERY_RESULT, &a);
  glGetQueryObjectuiv(q[1], GL_QUERY_RESULT, &b);
  return {a == 1 && b == 0, fmt("GL_ANY_SAMPLES_PASSED: drawn %u (want 1), empty %u (want 0)", a, b)};
}

Result t_timer_query() {
  make_fbo(64, 64);
  GLint bits = 0;
  glGetQueryiv(GL_TIME_ELAPSED, GL_QUERY_COUNTER_BITS, &bits);
  if (bits == 0) throw Skip{"GL_TIME_ELAPSED reports 0 counter bits (no timer query support)"};
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  GLuint q;
  glGenQueries(1, &q);
  glBeginQuery(GL_TIME_ELAPSED, q);
  draw_full(p, 0, 1, 0);
  glEndQuery(GL_TIME_ELAPSED);
  GLuint64 ns = 0;
  glGetQueryObjectui64v(q, GL_QUERY_RESULT, &ns);
  // a tiny draw takes microseconds to a few milliseconds; require a plausible duration (0 < t < 1 s) so a garbage value passes no better than 0
  return {ns > 0 && ns < 1000000000ull, fmt("GL_TIME_ELAPSED around a draw: %llu ns (want 0 < t < 1 s), counter bits %d", static_cast<unsigned long long>(ns), bits)};
}


// ===== more compressed formats, interpolation, texture levels =====
Result t_tex_bptc() {
  make_fbo(64, 64);
  require_ext("GL_ARB_texture_compression_bptc");
  while (glGetError() != GL_NO_ERROR) {}
  const unsigned char block[16] = {0xC0, 0xFF, 0x1F, 0x00, 0x00, 0x00, 0xFE, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};  // BC7 mode 6, solid red
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x8E8C /* COMPRESSED_RGBA_BPTC_UNORM */, 4, 4, 0, 16, block);
  const GLenum e = glGetError();
  if (e != GL_NO_ERROR) throw Skip{fmt("BC7 upload rejected (glGetError=0x%x)", e)};
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 255, 1, 1, 6), "BPTC/BC7 solid red block, got " + show(px) + ", expected about (255,1,1)"};
}

Result t_tex_etc2() {
  make_fbo(64, 64);
  while (glGetError() != GL_NO_ERROR) {}
  // ETC2 RGB8 block in ETC1-compatible differential mode: base red (R5=31), zero deltas, zero indices.
  const unsigned char block[8] = {0xF8, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00};
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glCompressedTexImage2D(GL_TEXTURE_2D, 0, 0x9274 /* COMPRESSED_RGB8_ETC2 */, 4, 4, 0, 8, block);
  const GLenum e = glGetError();
  if (e != GL_NO_ERROR) throw Skip{fmt("ETC2 upload rejected (glGetError=0x%x); ETC2 is optional on desktop GL 3.3", e)};
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = texture(t, vec2(0.5)); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {px.r > 230 && px.g < 20 && px.b < 20, "ETC2 RGB8 base-red block, got " + show(px) + ", expected a strong red (r>230, g,b<20)"};
}

Result t_noperspective() {
  make_fbo(64, 64);
  GLuint p = make_program(
      "smooth out float tS; noperspective out float tN;\n"
      "void main() { vec2 c[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));\n"
      "  vec2 q = c[gl_VertexID]; float w = q.x > 0.5 ? 4.0 : 1.0;\n"
      "  tS = q.x; tN = q.x; gl_Position = vec4(mix(vec2(-1), vec2(1), q) * w, 0.0, w); }\n",
      "smooth in float tS; noperspective in float tN; uniform int uMode; out vec4 c;\n"
      "void main() { c = vec4(uMode == 0 ? tS : tN, 0, 0, 1); }\n");
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p, "uMode"), 0);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  Px smooth = read_px(32, 32);
  glUniform1i(glGetUniformLocation(p, "uMode"), 1);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  Px nop = read_px(32, 32);
  return {smooth.r >= 45 && smooth.r <= 60 && nop.r >= 122 && nop.r <= 138,
          fmt("left w=1, right w=4: perspective-correct %d (want about 52), noperspective %d (want about 129)", smooth.r, nop.r)};
}

Result t_tex_base_level() {
  make_fbo(64, 64);
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  unsigned char l0[4 * 4 * 4], l1[2 * 2 * 4], l2[4];
  for (int i = 0; i < 16; i++) { l0[i*4] = 255; l0[i*4+1] = 0; l0[i*4+2] = 0; l0[i*4+3] = 255; }
  for (int i = 0; i < 4; i++) { l1[i*4] = 0; l1[i*4+1] = 255; l1[i*4+2] = 0; l1[i*4+3] = 255; }
  l2[0] = 0; l2[1] = 0; l2[2] = 255; l2[3] = 255;
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, l0);
  glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, l1);
  glTexImage2D(GL_TEXTURE_2D, 2, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, l2);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 1);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = textureLod(t, vec2(0.5), 0.0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "GL_TEXTURE_BASE_LEVEL=1, textureLod 0 selects the green level, got " + show(px) + ", expected green"};
}

// ===== render-target variants =====
Result t_fbo_array_layer() {
  GLuint arr;
  glGenTextures(1, &arr);
  glBindTexture(GL_TEXTURE_2D_ARRAY, arr);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 8, 8, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  param_nearest_clamp(GL_TEXTURE_2D_ARRAY);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  for (int layer = 0; layer < 2; layer++) {
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, arr, 0, layer);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"array-layer attachment not supported (framebuffer incomplete)"};
    glViewport(0, 0, 8, 8);
    glClearColor(layer == 0 ? 1.0f : 0.0f, layer == 0 ? 0.0f : 1.0f, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  make_fbo(64, 64);
  glBindTexture(GL_TEXTURE_2D_ARRAY, arr);
  GLuint p = make_program(VS_QUAD, "uniform sampler2DArray t; uniform int uLayer; out vec4 c; void main(){ c = texelFetch(t, ivec3(4, 4, uLayer), 0); }\n");
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p, "uLayer"), 0);
  draw_full(p, 0, 0, 0);
  Px a = read_px(32, 32);
  glUniform1i(glGetUniformLocation(p, "uLayer"), 1);
  draw_full(p, 0, 0, 0);
  Px b = read_px(32, 32);
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0), "rendered into array layers 0 and 1, read back layer 0 " + show(a) + " (want red), layer 1 " + show(b) + " (want green)"};
}

Result t_fbo_cube_face() {
  GLuint cube;
  glGenTextures(1, &cube);
  glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
  for (int i = 0; i < 6; i++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  param_nearest_clamp(GL_TEXTURE_CUBE_MAP);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  const struct { GLenum face; float r, g, b; } faces[2] = {{GL_TEXTURE_CUBE_MAP_NEGATIVE_Z, 0, 0, 1}, {GL_TEXTURE_CUBE_MAP_POSITIVE_X, 1, 0, 0}};
  for (auto &fc : faces) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, fc.face, cube, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"cube-face attachment not supported (framebuffer incomplete)"};
    glViewport(0, 0, 8, 8);
    glClearColor(fc.r, fc.g, fc.b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  make_fbo(64, 64);
  glBindTexture(GL_TEXTURE_CUBE_MAP, cube);
  GLuint p = make_program(VS_QUAD, "uniform samplerCube t; uniform vec3 uDir; out vec4 c; void main(){ c = texture(t, uDir); }\n");
  glUseProgram(p);
  glUniform3f(glGetUniformLocation(p, "uDir"), 0, 0, -1);
  draw_full(p, 0, 0, 0);
  Px z = read_px(32, 32);
  glUniform3f(glGetUniformLocation(p, "uDir"), 1, 0, 0);
  draw_full(p, 0, 0, 0);
  Px x = read_px(32, 32);
  return {is(z, 0, 0, 255) && is(x, 255, 0, 0), "rendered into cube faces -Z and +X, sampled -Z " + show(z) + " (want blue), +X " + show(x) + " (want red)"};
}

Result t_fbo_mip_level() {
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  for (int l = 0; l < 4; l++) glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, 8 >> l, 8 >> l, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 3);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 2);  // the 2x2 level
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"mip-level attachment not supported (framebuffer incomplete)"};
  glViewport(0, 0, 2, 2);
  glClearColor(0, 1, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  make_fbo(64, 64);
  glBindTexture(GL_TEXTURE_2D, tex);
  GLuint p = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = textureLod(t, vec2(0.5), 2.0); }\n");
  draw_full(p, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "rendered into mip level 2, sampled it back, got " + show(px) + ", expected green"};
}

// Renders a quad at NDC z = 0 (window depth 0.5) into a depth-only FBO backed by a depth texture.
GLuint render_depth_only_texture() {
  GLuint dt;
  glGenTextures(1, &dt);
  glBindTexture(GL_TEXTURE_2D, dt);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 64, 64, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dt, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"depth-only framebuffer not supported (framebuffer incomplete)"};
  glViewport(0, 0, 64, 64);
  glEnable(GL_DEPTH_TEST);
  glClearDepth(1.0);
  glClear(GL_DEPTH_BUFFER_BIT);
  GLuint p = make_program(VS_QUAD, FS_COLOR);
  draw_full(p, 0, 0, 0, 1, 0.0f);
  return dt;
}

Result t_fbo_depth_sample() {
  GLuint dt = render_depth_only_texture();
  make_fbo(64, 64);
  glDisable(GL_DEPTH_TEST);
  glBindTexture(GL_TEXTURE_2D, dt);
  GLuint q = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).r, 0, 0, 1); }\n");
  draw_full(q, 0, 0, 0);
  Px px = read_px(32, 32);
  return {is(px, 128, 0, 0, 3), "depth-only FBO, depth texture sampled in a shader: red=" + fmt("%d", px.r) + " (want about 128 = 0.5)"};
}

Result t_readpixels_depth() {
  render_depth_only_texture();
  float d = -1;
  glReadPixels(32, 32, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &d);
  return {std::fabs(d - 0.5f) < 0.01f, fmt("glReadPixels(GL_DEPTH_COMPONENT) from a depth-only FBO: %g, expected 0.5", d)};
}

Result t_readback_bgra() {
  make_fbo(64, 64);
  glClearColor(1.0f, 0.5f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  unsigned char p[4] = {0};
  glReadPixels(32, 32, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, p);
  const bool ok = p[0] < 5 && p[1] >= 126 && p[1] <= 129 && p[2] > 250 && p[3] > 250;
  return {ok, fmt("glReadPixels GL_BGRA of orange: bytes %d,%d,%d,%d, expected 0,128,255,255", p[0], p[1], p[2], p[3])};
}

Result t_float16_target() {
  make_fbo(8, 8, 1, GL_RGBA16F, 0, true);
  glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  float px[4] = {0};
  glReadPixels(4, 4, 1, 1, GL_RGBA, GL_FLOAT, px);
  const bool ok = std::fabs(px[0] - 0.25f) < 1e-3f && std::fabs(px[1] - 0.5f) < 1e-3f && std::fabs(px[2] - 0.75f) < 1e-3f;
  return {ok, fmt("RGBA16F target, got (%g,%g,%g), expected (0.25,0.5,0.75)", px[0], px[1], px[2])};
}

Result t_int_target() {
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  while (glGetError() != GL_NO_ERROR) {}
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, 8, 8, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
  if (glGetError() != GL_NO_ERROR) throw Skip{"R32UI texture format not supported -- NOTE: GL 3.3 core requires it"};
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"R32UI render target not supported (framebuffer incomplete)"};
  glViewport(0, 0, 8, 8);
  GLuint p = make_program(VS_QUAD, "layout(location=0) out uint c; void main(){ c = 1234u; }\n");
  draw_full(p, 0, 0, 0);
  GLuint v = 0;
  glReadPixels(4, 4, 1, 1, GL_RED_INTEGER, GL_UNSIGNED_INT, &v);
  return {v == 1234u, fmt("R32UI render target, shader wrote 1234, read back %u", v)};
}

Result t_ubo_range() {
  make_fbo(64, 64);
  GLint align = 0;
  glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
  if (align <= 0 || align > 4096) return {false, fmt("implausible GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT %d", align)};
  GLuint p = make_program(VS_QUAD, "layout(std140) uniform B { vec4 color; }; out vec4 c; void main(){ c = color; }\n");
  glUniformBlockBinding(p, glGetUniformBlockIndex(p, "B"), 0);
  GLuint buf;
  glGenBuffers(1, &buf);
  glBindBuffer(GL_UNIFORM_BUFFER, buf);
  glBufferData(GL_UNIFORM_BUFFER, 2 * align, nullptr, GL_STATIC_DRAW);
  const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
  glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof red, red);
  glBufferSubData(GL_UNIFORM_BUFFER, align, sizeof green, green);
  glBindBufferRange(GL_UNIFORM_BUFFER, 0, buf, 0, 16);
  draw_full(p, 0, 0, 0);
  Px a = read_px(32, 32);
  glBindBufferRange(GL_UNIFORM_BUFFER, 0, buf, align, 16);
  draw_full(p, 0, 0, 0);
  Px b = read_px(32, 32);
  return {is(a, 255, 0, 0) && is(b, 0, 255, 0), "glBindBufferRange offset 0 -> " + show(a) + " (want red), " + fmt("offset %d -> ", align) + show(b) + " (want green)"};
}

Result t_clear_buffer() {
  GLuint ct, ds;
  glGenTextures(1, &ct);
  glBindTexture(GL_TEXTURE_2D, ct);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  param_nearest_clamp(GL_TEXTURE_2D);
  glGenTextures(1, &ds);
  glBindTexture(GL_TEXTURE_2D, ds);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, 64, 64, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
  param_nearest_clamp(GL_TEXTURE_2D);
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ct, 0);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, ds, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw Skip{"depth-stencil texture attachment not supported (framebuffer incomplete)"};
  glViewport(0, 0, 64, 64);
  const float green[4] = {0, 1, 0, 1};
  glClearBufferfv(GL_COLOR, 0, green);
  glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 7);
  Px c = read_px(32, 32);
  unsigned char st = 0;
  glReadPixels(32, 32, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, &st);
  // depth is checked through a shader, so a broken depth read-back (see readpixels_depth) cannot hide or fake it
  make_fbo(64, 64);
  glBindTexture(GL_TEXTURE_2D, ds);
  GLuint q = make_program(VS_QUAD, "uniform sampler2D t; out vec4 c; void main(){ c = vec4(texture(t, vec2(0.5)).r, 0, 0, 1); }\n");
  draw_full(q, 0, 0, 0);
  Px d = read_px(32, 32);
  return {is(c, 0, 255, 0) && is(d, 64, 0, 0, 3) && st == 7,
          "glClearBuffer: colour " + show(c) + " (want green), depth sampled red=" + fmt("%d (want about 64 = 0.25), stencil %d (want 7)", d.r, st)};
}

Result t_line_width() {
  make_fbo(64, 64);
  GLfloat range[2] = {0, 0};
  glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, range);
  if (range[1] <= 1.0f) throw Skip{fmt("wide lines not supported (GL_ALIASED_LINE_WIDTH_RANGE max %g)", range[1])};
  GLuint p = make_program(VS_TRI, FS_COLOR);
  glUseProgram(p);
  const float v[6] = {-0.9f, 0, 0.9f, 0, 0, 0};
  glUniform2fv(glGetUniformLocation(p, "uV"), 3, v);
  glUniform4f(glGetUniformLocation(p, "uColor"), 0, 1, 0, 1);
  glLineWidth(6.0f);
  glDrawArrays(GL_LINES, 0, 2);
  Px mid = read_px(32, 32), up = read_px(32, 34), down = read_px(32, 29);
  return {is(mid, 0, 255, 0) && is(up, 0, 255, 0) && is(down, 0, 255, 0),
          "6-pixel-wide line, centre " + show(mid) + ", +2px " + show(up) + ", -3px " + show(down) + " (all want green)"};
}

Result t_limits_3_3() {
  struct L { const char *name; GLenum e; GLint min; };
  const L limits[] = {
      {"MAX_TEXTURE_SIZE", GL_MAX_TEXTURE_SIZE, 1024},           {"MAX_3D_TEXTURE_SIZE", GL_MAX_3D_TEXTURE_SIZE, 256},
      {"MAX_CUBE_MAP_TEXTURE_SIZE", GL_MAX_CUBE_MAP_TEXTURE_SIZE, 1024}, {"MAX_ARRAY_TEXTURE_LAYERS", GL_MAX_ARRAY_TEXTURE_LAYERS, 256},
      {"MAX_RENDERBUFFER_SIZE", GL_MAX_RENDERBUFFER_SIZE, 1024}, {"MAX_COLOR_ATTACHMENTS", GL_MAX_COLOR_ATTACHMENTS, 8},
      {"MAX_DRAW_BUFFERS", GL_MAX_DRAW_BUFFERS, 8},              {"MAX_SAMPLES", GL_MAX_SAMPLES, 4},
      {"MAX_TEXTURE_IMAGE_UNITS", GL_MAX_TEXTURE_IMAGE_UNITS, 16}, {"MAX_VERTEX_ATTRIBS", GL_MAX_VERTEX_ATTRIBS, 16},
      {"MAX_UNIFORM_BLOCK_SIZE", GL_MAX_UNIFORM_BLOCK_SIZE, 16384}, {"MAX_UNIFORM_BUFFER_BINDINGS", GL_MAX_UNIFORM_BUFFER_BINDINGS, 36},
      {"MAX_VERTEX_UNIFORM_BLOCKS", GL_MAX_VERTEX_UNIFORM_BLOCKS, 12}, {"MAX_FRAGMENT_UNIFORM_BLOCKS", GL_MAX_FRAGMENT_UNIFORM_BLOCKS, 12},
      {"MAX_VERTEX_OUTPUT_COMPONENTS", GL_MAX_VERTEX_OUTPUT_COMPONENTS, 64}, {"MAX_FRAGMENT_INPUT_COMPONENTS", GL_MAX_FRAGMENT_INPUT_COMPONENTS, 128}, {"MAX_COMBINED_TEXTURE_IMAGE_UNITS", GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, 48}};
  std::string all, low;
  for (const L &l : limits) {
    GLint v = 0;
    while (glGetError() != GL_NO_ERROR) {}
    glGetIntegerv(l.e, &v);
    if (glGetError() != GL_NO_ERROR) { low += fmt(" %s=query rejected", l.name); continue; }
    all += fmt(" %s=%d", l.name, v);
    if (v < l.min) low += fmt(" %s=%d(<%d)", l.name, v, l.min);
  }
  return {low.empty(), low.empty() ? "all GL 3.3 minimum limits met:" + all : "below the GL 3.3 minimum:" + low + " | all:" + all};
}

// ===== ported from the old gl_probe tests: stages and features that differ between GL stacks =====
Result t_transform_feedback() {
  GLuint p = make_program_stages(
      {{GL_VERTEX_SHADER, "in float x; out float y; void main(){ y = x * 2.0; gl_Position = vec4(0, 0, 0, 1); }\n"},
       {GL_FRAGMENT_SHADER, "out vec4 c; void main(){ c = vec4(1); }\n"}},
      "330 core", [](GLuint prog) {
        const char *varyings[] = {"y"};
        glTransformFeedbackVaryings(prog, 1, varyings, GL_INTERLEAVED_ATTRIBS);
      });
  float input[4] = {1, 2, 3, 4}, zeros[4] = {0};
  GLuint in, out;
  glGenBuffers(1, &in);
  glBindBuffer(GL_ARRAY_BUFFER, in);
  glBufferData(GL_ARRAY_BUFFER, sizeof input, input, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, nullptr);
  glEnableVertexAttribArray(0);
  glGenBuffers(1, &out);
  glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, out);
  glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof zeros, zeros, GL_STATIC_READ);
  glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, out);
  glUseProgram(p);
  glEnable(GL_RASTERIZER_DISCARD);
  glBeginTransformFeedback(GL_POINTS);
  glDrawArrays(GL_POINTS, 0, 4);
  glEndTransformFeedback();
  glDisable(GL_RASTERIZER_DISCARD);
  float res[4] = {0};
  glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, out);
  glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof res, res);
  glDisableVertexAttribArray(0);
  const bool ok = res[0] == 2 && res[1] == 4 && res[2] == 6 && res[3] == 8;
  return {ok, fmt("transform feedback captured %g,%g,%g,%g, expected 2,4,6,8", res[0], res[1], res[2], res[3])};
}

Result t_geometry_shader() {
  make_fbo(64, 64);
  GLuint p = make_program_stages(
      {{GL_VERTEX_SHADER, "void main(){ gl_Position = vec4(0, 0, 0, 1); }\n"},
       {GL_GEOMETRY_SHADER, "layout(points) in; layout(triangle_strip, max_vertices = 3) out;\n"
                            "void main(){ gl_Position = vec4(-1,-1,0,1); EmitVertex(); gl_Position = vec4(3,-1,0,1); EmitVertex();\n"
                            "  gl_Position = vec4(-1,3,0,1); EmitVertex(); EndPrimitive(); }\n"},
       {GL_FRAGMENT_SHADER, "out vec4 c; void main(){ c = vec4(0, 1, 0, 1); }\n"}},
      "330 core");
  glUseProgram(p);
  glDrawArrays(GL_POINTS, 0, 1);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "geometry shader turns a point into a covering triangle, got " + show(px) + ", expected green"};
}

Result t_tessellation() {
  make_fbo(64, 64);
  GLuint p = make_program_stages(
      {{GL_VERTEX_SHADER, "void main(){ vec2 q[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3)); gl_Position = vec4(q[gl_VertexID], 0, 1); }\n"},
       {GL_TESS_CONTROL_SHADER, "layout(vertices = 3) out;\n"
                                "void main(){ gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
                                "  if (gl_InvocationID == 0) { gl_TessLevelOuter[0] = 1.0; gl_TessLevelOuter[1] = 1.0; gl_TessLevelOuter[2] = 1.0; gl_TessLevelInner[0] = 1.0; } }\n"},
       {GL_TESS_EVALUATION_SHADER, "layout(triangles, equal_spacing, cw) in;\n"
                                   "void main(){ gl_Position = gl_TessCoord.x * gl_in[0].gl_Position + gl_TessCoord.y * gl_in[1].gl_Position + gl_TessCoord.z * gl_in[2].gl_Position; }\n"},
       {GL_FRAGMENT_SHADER, "out vec4 c; void main(){ c = vec4(0, 1, 0, 1); }\n"}},
      "400 core");
  glUseProgram(p);
  glPatchParameteri(GL_PATCH_VERTICES, 3);
  glDrawArrays(GL_PATCHES, 0, 3);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), "GLSL 4.00 tessellation pipeline, got " + show(px) + ", expected green"};
}

Result glsl_draw(const char *version, const char *label) {
  make_fbo(64, 64);
  GLuint p = make_program(VS_QUAD, FS_COLOR, version);
  draw_full(p, 0, 1, 0);
  Px px = read_px(32, 32);
  return {is(px, 0, 255, 0), std::string(label) + " shaders draw, got " + show(px) + ", expected green"};
}
Result t_glsl_330() { return glsl_draw("330 core", "GLSL 3.30"); }
Result t_glsl_410() { return glsl_draw("410 core", "GLSL 4.10"); }

void register_tests() {
  tests() = {{"tex_mip_manual", t_tex_mip_manual}, {"tex_genmip", t_tex_genmip}, {"tex_srgb", t_tex_srgb},
             {"tex_array", t_tex_array},           {"ubo", t_ubo},                {"instancing", t_instancing},
             {"mrt", t_mrt},                       {"blend", t_blend},            {"depth_test", t_depth_test},
             {"depth_clamp", t_depth_clamp},       {"blit_scale", t_blit_scale},  {"msaa_resolve", t_msaa_resolve},
             {"float_target", t_float_target},     {"occlusion_query", t_occlusion_query},
             {"fence_sync", t_fence_sync},         {"map_buffer", t_map_buffer},  {"wireframe", t_wireframe},
             {"stencil", t_stencil},               {"scissor", t_scissor},
             {"tex_cube", t_tex_cube}, {"tex_3d", t_tex_3d}, {"tex_buffer", t_tex_buffer},
             {"sampler_objects", t_sampler_objects}, {"tex_swizzle", t_tex_swizzle}, {"tex_int", t_tex_int},
             {"tex_rg8", t_tex_rg8}, {"tex_r16f", t_tex_r16f}, {"tex_rgb10a2", t_tex_rgb10a2},
             {"tex_depth_shadow", t_tex_depth_shadow}, {"wrap_modes", t_wrap_modes}, {"border_clamp", t_border_clamp},
             {"tex_s3tc", t_tex_s3tc}, {"tex_rgtc", t_tex_rgtc}, {"cube_seamless", t_cube_seamless}, {"cube_seamless_toggle", t_cube_seamless_toggle},
             {"attrib_int", t_attrib_int}, {"attrib_divisor", t_attrib_divisor}, {"primitive_restart", t_primitive_restart},
             {"draw_base_vertex", t_draw_base_vertex}, {"multi_draw", t_multi_draw}, {"point_sprite", t_point_sprite},
             {"dual_source_blend", t_dual_source_blend}, {"frag_depth", t_frag_depth}, {"discard", t_discard},
             {"clip_distance", t_clip_distance}, {"flat_provoking", t_flat_provoking}, {"derivatives", t_derivatives},
             {"uniform_struct_array", t_uniform_struct_array}, {"logic_op", t_logic_op},
             {"framebuffer_srgb", t_framebuffer_srgb}, {"buffer_copy", t_buffer_copy}, {"pbo_readback", t_pbo_readback},
             {"any_samples_passed", t_any_samples_passed}, {"timer_query", t_timer_query},
             {"tex_bptc", t_tex_bptc}, {"tex_etc2", t_tex_etc2}, {"noperspective", t_noperspective},
             {"tex_base_level", t_tex_base_level}, {"fbo_array_layer", t_fbo_array_layer}, {"fbo_cube_face", t_fbo_cube_face},
             {"fbo_mip_level", t_fbo_mip_level}, {"fbo_depth_sample", t_fbo_depth_sample}, {"readpixels_depth", t_readpixels_depth}, {"readback_bgra", t_readback_bgra},
             {"float16_target", t_float16_target}, {"int_target", t_int_target}, {"ubo_range", t_ubo_range},
             {"clear_buffer", t_clear_buffer}, {"line_width", t_line_width}, {"limits_3_3", t_limits_3_3},
             {"transform_feedback", t_transform_feedback}, {"geometry_shader", t_geometry_shader},
             {"tessellation", t_tessellation}, {"glsl_330", t_glsl_330}, {"glsl_410", t_glsl_410}};
}

}  // namespace

int main(int argc, char **argv) {
  register_tests();
  bool native = false;
  std::string mode = "list";
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--native")) native = true;
    else mode = argv[i];
  }
  if (mode == "list") {
    for (auto &t : tests()) std::printf("%s\n", t.first.c_str());
    return 0;
  }
  const Test *test = nullptr;
  for (auto &t : tests())
    if (t.first == mode) test = &t.second;
  if (!test) {
    std::fprintf(stderr, "unknown test %s\n", mode.c_str());
    return 2;
  }

  glctx::Context egl;
  glctx::SdlContext sdl;
  glctx::Config config;  // OpenGL 3.3 core
  std::string error;
  const glctx::Info *info = nullptr;
  if (native) {
    if (!SDL_Init(SDL_INIT_VIDEO) || !sdl.create(config, "gl_sweep", 64, 64, SDL_WINDOW_HIDDEN, error)) {
      std::printf("gl.sweep.%s=skip (no native GL 3.3 core context: %s)\n", mode.c_str(), error.empty() ? SDL_GetError() : error.c_str());
      return 0;
    }
    info = &sdl.info();
  } else {
    if (!egl.create(config, error)) {
      std::printf("gl.sweep.%s=skip (no GL 3.3 core context: %s)\n", mode.c_str(), error.c_str());
      return 0;
    }
    info = &egl.info();
  }
  std::printf("gl.context=%s | %s\n", info->version.c_str(), info->renderer.c_str());
  GLuint vao;  // core profile needs a bound VAO even for attribute-less draws
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  while (glGetError() != GL_NO_ERROR) {}
  try {
    Result r = (*test)();
    const GLenum e = glGetError();
    if (r.pass && e != GL_NO_ERROR) {
      r.pass = false;
      r.detail += fmt(" -- but glGetError=0x%x", e);
    } else if (!r.pass && e != GL_NO_ERROR) {
      r.detail += fmt(" [glGetError=0x%x]", e);  // a failing test with a pending GL error: say which
    }
    std::printf("gl.sweep.%s=%s (%s)\n", mode.c_str(), r.pass ? "pass" : "fail", r.detail.c_str());
  } catch (const Skip &sk) {
    std::printf("gl.sweep.%s=skip (%s)\n", mode.c_str(), sk.why.c_str());
  } catch (const std::exception &ex) {
    std::printf("gl.sweep.%s=fail (%s)\n", mode.c_str(), ex.what());
  }
  return 0;
}
