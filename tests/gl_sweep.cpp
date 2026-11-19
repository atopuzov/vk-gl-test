// OpenGL 3.3 core feature sweep. Each test renders something small off-screen and checks pixels (or
// query results). Run one test per process: `gl_sweep list` prints the names, `gl_sweep <name>` runs one.
// Output: "gl.sweep.<name>=pass|fail|skip (details)". Uses the same glctx library as the app, so it also
// exercises the production context creation. Needs MESA_GL_VERSION_OVERRIDE on the Metal-backed drivers
// (they natively stop at GL 2.1, see docs/OBSERVATIONS.md).
#include <glad/gl.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "glctx/gl_context.h"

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
GLuint make_shader(GLenum type, const std::string &body) {
  const std::string src = "#version 330 core\n" + body;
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

GLuint make_program(const std::string &vs, const std::string &fs) {
  GLuint p = glCreateProgram();
  glAttachShader(p, make_shader(GL_VERTEX_SHADER, vs));
  glAttachShader(p, make_shader(GL_FRAGMENT_SHADER, fs));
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
Fbo make_fbo(int w, int h, int ncolor = 1, GLenum ifmt = GL_RGBA8, int depth_kind = 0) {
  Fbo f;
  f.w = w;
  f.h = h;
  glGenFramebuffers(1, &f.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, f.fbo);
  for (int i = 0; i < ncolor; i++) {
    glGenTextures(1, &f.color[i]);
    glBindTexture(GL_TEXTURE_2D, f.color[i]);
    const GLenum type = ifmt == GL_RGBA32F ? GL_FLOAT : GL_UNSIGNED_BYTE;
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
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    throw std::runtime_error("framebuffer incomplete");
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
  Fbo f = make_fbo(8, 8, 1, GL_RGBA32F);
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

void register_tests() {
  tests() = {{"tex_mip_manual", t_tex_mip_manual}, {"tex_genmip", t_tex_genmip}, {"tex_srgb", t_tex_srgb},
             {"tex_array", t_tex_array},           {"ubo", t_ubo},                {"instancing", t_instancing},
             {"mrt", t_mrt},                       {"blend", t_blend},            {"depth_test", t_depth_test},
             {"depth_clamp", t_depth_clamp},       {"blit_scale", t_blit_scale},  {"msaa_resolve", t_msaa_resolve},
             {"float_target", t_float_target},     {"occlusion_query", t_occlusion_query},
             {"fence_sync", t_fence_sync},         {"map_buffer", t_map_buffer},  {"wireframe", t_wireframe},
             {"stencil", t_stencil},               {"scissor", t_scissor}};
}

}  // namespace

int main(int argc, char **argv) {
  register_tests();
  const std::string mode = argc > 1 ? argv[1] : "list";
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

  glctx::Context gl;
  glctx::Config config;  // OpenGL 3.3 core
  std::string error;
  if (!gl.create(config, error)) {
    std::printf("gl.sweep.%s=skip (no GL 3.3 core context: %s)\n", mode.c_str(), error.c_str());
    return 0;
  }
  std::printf("gl.context=%s | %s\n", gl.info().version.c_str(), gl.info().renderer.c_str());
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
    }
    std::printf("gl.sweep.%s=%s (%s)\n", mode.c_str(), r.pass ? "pass" : "fail", r.detail.c_str());
  } catch (const std::exception &ex) {
    std::printf("gl.sweep.%s=fail (%s)\n", mode.c_str(), ex.what());
  }
  return 0;
}
