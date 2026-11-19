// Performance probe for the GL stacks. Same cube scene and shaders as the app, built on glctx.
//   gl_bench [--native] [--visible] [--frames N] [--dump out.bmp]
// Prints "bench.<scenario>.<key>=<value>" lines (times in milliseconds, median and 95th percentile over N
// frames after a warm-up). Backends: Mesa Zink via EGL surfaceless (default; needs the same environment as
// gl_sweep, see tests/run_probes.sh) or --native (Apple OpenGL through SDL's GL API).
// Vsync is off everywhere. The window is hidden unless --visible is given; the "present" part of the Zink
// frame is only representative when the window is visible.
//
// Scenarios:
//   context   time to create the GL context
//   compile   cold shader compile + link + first draw (cube shaders, then a heavier shader)
//   stages    per resolution, in an FBO: draw + glFinish (GPU time, roughly), then glReadPixels
//   frame     per resolution, a complete frame as the app does it: Zink = draw, readback, SDL texture upload,
//             present; native = draw into the window and swap (+ glFinish so the GPU work is included);
//             native_readback = the same plus a glReadPixels
//   draws     many small draws per frame (draw-call throughput)
//   fill      full-screen pass with a heavy fragment shader (fill rate)
#include <glad/gl.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "glctx/gl_context.h"
#include "glctx/sdl_gl_context.h"

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

struct Stats {
  double median = 0, p95 = 0;
};
Stats stats(std::vector<double> v) {
  Stats s;
  if (v.empty()) return s;
  std::sort(v.begin(), v.end());
  s.median = v[v.size() / 2];
  s.p95 = v[std::min(v.size() - 1, static_cast<size_t>(std::ceil(v.size() * 0.95)) - 1)];
  return s;
}
void report(const std::string &key, const std::vector<double> &v) {
  const Stats s = stats(v);
  std::printf("bench.%s.median_ms=%.3f\nbench.%s.p95_ms=%.3f\n", key.c_str(), s.median, key.c_str(), s.p95);
}

// ---- the app's cube scene ----
struct Mat4 { float m[16]; };
Mat4 identity() { Mat4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f; return r; }
Mat4 mul(const Mat4 &a, const Mat4 &b) {
  Mat4 r{};
  for (int c = 0; c < 4; c++)
    for (int row = 0; row < 4; row++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
      r.m[c * 4 + row] = s;
    }
  return r;
}
Mat4 perspective(float fovy, float aspect, float zn, float zf) {
  const float f = 1.0f / std::tan(fovy * 0.5f);
  Mat4 r{};
  r.m[0] = f / aspect; r.m[5] = f; r.m[10] = (zf + zn) / (zn - zf); r.m[11] = -1.0f; r.m[14] = (2.0f * zf * zn) / (zn - zf);
  return r;
}
Mat4 translate(float x, float y, float z) { Mat4 r = identity(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
Mat4 rotate_y(float a) { Mat4 r = identity(); r.m[0] = std::cos(a); r.m[8] = std::sin(a); r.m[2] = -std::sin(a); r.m[10] = std::cos(a); return r; }
Mat4 rotate_x(float a) { Mat4 r = identity(); r.m[5] = std::cos(a); r.m[9] = -std::sin(a); r.m[6] = std::sin(a); r.m[10] = std::cos(a); return r; }

const char *kVertexShader = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
uniform mat4 uMvp;
uniform mat4 uModel;
out vec3 vNormal;
out vec3 vColor;
void main() {
  vNormal = mat3(uModel) * aNormal;
  vColor = aColor;
  gl_Position = uMvp * vec4(aPos, 1.0);
}
)";
const char *kFragmentShader = R"(#version 330 core
in vec3 vNormal;
in vec3 vColor;
uniform vec3 uLightDir;
out vec4 oColor;
void main() {
  float d = max(dot(normalize(vNormal), normalize(uLightDir)), 0.0);
  oColor = vec4(vColor * (0.25 + 0.75 * d), 1.0);
}
)";
// Heavy fragment shader for the fill-rate and the second compile measurement: a loop of dependent maths.
const char *kHeavyVs = "#version 330 core\nvoid main(){ vec2 c[4]=vec2[4](vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(1,1)); gl_Position=vec4(c[gl_VertexID],0,1); }\n";
const char *kHeavyFs = R"(#version 330 core
uniform float uSeed; out vec4 c;
void main() {
  vec2 p = gl_FragCoord.xy * 0.001 + uSeed;
  float a = 0.0;
  for (int i = 0; i < 128; i++) { p = vec2(sin(p.y * 1.7 + a), cos(p.x * 1.3 - a)); a += p.x * p.y * 0.01; }
  c = vec4(fract(a), 0.5, 0.5, 1.0);
}
)";

GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    std::fprintf(stderr, "shader compile failed: %s\n", log);
    std::exit(1);
  }
  return s;
}
GLuint program(const char *vs, const char *fs) {
  GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs), p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    std::fprintf(stderr, "program link failed\n");
    std::exit(1);
  }
  return p;
}

struct Cube {
  GLuint vao = 0, vbo = 0, ebo = 0, prog = 0;
  GLint uMvp = -1, uModel = -1, uLight = -1;
  GLsizei count = 0;
  void build_geometry() {
    struct V { float p[3], n[3], c[3]; };
    const float faces[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    const float colors[6][3] = {{0.9f, 0.3f, 0.3f}, {0.3f, 0.9f, 0.3f}, {0.3f, 0.4f, 0.9f},
                                {0.9f, 0.8f, 0.2f}, {0.8f, 0.3f, 0.9f}, {0.2f, 0.8f, 0.8f}};
    std::vector<V> verts;
    std::vector<unsigned short> idx;
    for (int f = 0; f < 6; f++) {
      const float *n = faces[f];
      float u[3], v[3];
      if (n[0] != 0) { u[0] = 0; u[1] = 1; u[2] = 0; v[0] = 0; v[1] = 0; v[2] = 1; }
      else if (n[1] != 0) { u[0] = 1; u[1] = 0; u[2] = 0; v[0] = 0; v[1] = 0; v[2] = 1; }
      else { u[0] = 1; u[1] = 0; u[2] = 0; v[0] = 0; v[1] = 1; v[2] = 0; }
      const int su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
      const unsigned short base = static_cast<unsigned short>(verts.size());
      for (int k = 0; k < 4; k++) {
        V vert;
        for (int a = 0; a < 3; a++) { vert.p[a] = n[a] + su[k] * u[a] + sv[k] * v[a]; vert.n[a] = n[a]; vert.c[a] = colors[f][a]; }
        verts.push_back(vert);
      }
      float cr = (u[1] * v[2] - u[2] * v[1]) * n[0] + (u[2] * v[0] - u[0] * v[2]) * n[1] + (u[0] * v[1] - u[1] * v[0]) * n[2];
      const unsigned short ccw[6] = {0, 1, 2, 0, 2, 3}, cw[6] = {0, 2, 1, 0, 3, 2};
      for (int k = 0; k < 6; k++) idx.push_back(base + (cr > 0 ? ccw[k] : cw[k]));
    }
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(V)), verts.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &ebo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(unsigned short)), idx.data(), GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, p)));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, n)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, c)));
    glEnableVertexAttribArray(2);
    count = static_cast<GLsizei>(idx.size());
  }
  void build_program() {
    prog = program(kVertexShader, kFragmentShader);
    uMvp = glGetUniformLocation(prog, "uMvp");
    uModel = glGetUniformLocation(prog, "uModel");
    uLight = glGetUniformLocation(prog, "uLightDir");
  }
  // The app's frame content, for animation time t (seconds) at w x h. The target framebuffer must be bound.
  void draw(int w, int h, float t) const {
    glViewport(0, 0, w, h);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CCW);
    glCullFace(GL_BACK);
    glClearColor(0.08f, 0.09f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const Mat4 model = mul(rotate_y(t * 0.9f), rotate_x(t * 0.55f));
    const Mat4 view = mul(translate(0, 0, -6.0f), mul(rotate_x(0.55f), rotate_y(-0.4f)));
    const Mat4 proj = perspective(0.9f, static_cast<float>(w) / h, 0.1f, 50.0f);
    const Mat4 mvp = mul(proj, mul(view, model));
    glUseProgram(prog);
    glUniformMatrix4fv(uMvp, 1, GL_FALSE, mvp.m);
    glUniformMatrix4fv(uModel, 1, GL_FALSE, model.m);
    glUniform3f(uLight, 0.4f, 0.7f, 0.6f);
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, nullptr);
  }
};

struct Target {
  GLuint fbo = 0, color = 0, depth = 0;
  int w = 0, h = 0;
  void make(int nw, int nh) {
    destroy();
    w = nw;
    h = nh;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      std::fprintf(stderr, "framebuffer incomplete\n");
      std::exit(1);
    }
  }
  void destroy() {
    if (fbo) { glDeleteFramebuffers(1, &fbo); glDeleteRenderbuffers(1, &color); glDeleteRenderbuffers(1, &depth); }
    fbo = color = depth = 0;
  }
};

struct Res { int w, h; };
const Res kRes[] = {{640, 400}, {960, 600}, {1920, 1200}};

bool save_bmp(const char *path, const std::vector<unsigned char> &px, int w, int h) {  // px is bottom-up RGBA
  SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
  if (!s) return false;
  for (int y = 0; y < h; y++)
    std::memcpy(static_cast<unsigned char *>(s->pixels) + static_cast<size_t>(y) * s->pitch,
                px.data() + static_cast<size_t>(h - 1 - y) * w * 4, static_cast<size_t>(w) * 4);
  const bool ok = SDL_SaveBMP(s, path);
  SDL_DestroySurface(s);
  return ok;
}

}  // namespace

int main(int argc, char **argv) {
  bool native = false, visible = false;
  int frames = 200;
  const char *dump = nullptr;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--native")) native = true;
    else if (!std::strcmp(argv[i], "--visible")) visible = true;
    else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
    else {
      std::fprintf(stderr, "usage: %s [--native] [--visible] [--frames N] [--dump out.bmp]\n", argv[0]);
      return 2;
    }
  }
  const int warmup = 30;

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  glctx::Config config;
  std::string error;
  glctx::Context egl;
  glctx::SdlContext sdl;
  SDL_Window *window = nullptr;
  SDL_Renderer *renderer2d = nullptr;
  const glctx::Info *info = nullptr;

  const auto t_ctx = Clock::now();
  const Uint64 wflags = visible ? 0 : SDL_WINDOW_HIDDEN;
  if (native) {
    if (!sdl.create(config, "gl_bench", 960, 600, wflags, error)) {
      std::fprintf(stderr, "native context failed: %s\n", error.c_str());
      return 1;
    }
    sdl.set_vsync(false);
    window = sdl.window();
    info = &sdl.info();
  } else {
    if (!egl.create(config, error)) {
      std::fprintf(stderr, "context failed: %s\n", error.c_str());
      return 1;
    }
    info = &egl.info();
    window = SDL_CreateWindow("gl_bench", 960, 600, wflags);
    renderer2d = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer2d) {
      std::fprintf(stderr, "SDL window/renderer failed: %s\n", SDL_GetError());
      return 1;
    }
    const bool vs_ok = SDL_SetRenderVSync(renderer2d, 0);
    int vs = -1;
    SDL_GetRenderVSync(renderer2d, &vs);
    std::printf("bench.sdl_renderer=%s vsync_request_ok=%d vsync_now=%d\n", SDL_GetRendererName(renderer2d), vs_ok ? 1 : 0, vs);
  }
  const double ctx_ms = ms_since(t_ctx);
  std::printf("bench.backend=%s\nbench.gl=%s | %s\nbench.window=%s\nbench.frames=%d (warm-up %d)\n", native ? "native" : "zink",
              info->version.c_str(), info->renderer.c_str(), visible ? "visible" : "hidden", frames, warmup);
  std::printf("bench.context.create_ms=%.1f\n", ctx_ms);

  // core profile needs a VAO for attribute-less draws
  GLuint empty_vao;
  glGenVertexArrays(1, &empty_vao);

  // ---- compile: cold cube shaders, then the heavy shader, each followed by a first draw ----
  Cube cube;
  {
    Target tg;
    tg.make(640, 400);
    const auto t0 = Clock::now();
    cube.build_geometry();
    cube.build_program();
    const double compile_ms = ms_since(t0);
    const auto t1 = Clock::now();
    cube.draw(tg.w, tg.h, 0.0f);
    glFinish();
    const double first_draw_ms = ms_since(t1);
    std::printf("bench.compile.cube_compile_link_ms=%.2f\nbench.compile.cube_first_draw_ms=%.2f\n", compile_ms, first_draw_ms);

    const auto t2 = Clock::now();
    GLuint heavy = program(kHeavyVs, kHeavyFs);
    const double heavy_compile = ms_since(t2);
    const auto t3 = Clock::now();
    glUseProgram(heavy);
    glBindVertexArray(empty_vao);
    glUniform1f(glGetUniformLocation(heavy, "uSeed"), 0.1f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glFinish();
    std::printf("bench.compile.heavy_compile_link_ms=%.2f\nbench.compile.heavy_first_draw_ms=%.2f\n", heavy_compile, ms_since(t3));
    glDeleteProgram(heavy);
    tg.destroy();
  }

  // ---- dump: frame 60 of the app's animation at 960x600 as a BMP (compare with the app's --screenshot) ----
  if (dump) {
    Target tg;
    tg.make(960, 600);
    glBindFramebuffer(GL_FRAMEBUFFER, tg.fbo);
    cube.draw(960, 600, 59.0f / 60.0f);  // the app's last frame of "--frames 60" has frame index 59
    std::vector<unsigned char> px(960 * 600 * 4);
    glReadPixels(0, 0, 960, 600, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (!save_bmp(dump, px, 960, 600)) std::fprintf(stderr, "save failed: %s\n", SDL_GetError());
    else std::printf("saved %s\n", dump);
    tg.destroy();
  }

  // ---- stages: draw + finish, then read-back, in an FBO ----
  for (const Res &r : kRes) {
    Target tg;
    tg.make(r.w, r.h);
    std::vector<unsigned char> px(static_cast<size_t>(r.w) * r.h * 4);
    std::vector<double> draw_ms, read_ms;
    for (int i = 0; i < warmup + frames; i++) {
      glBindFramebuffer(GL_FRAMEBUFFER, tg.fbo);
      const auto t0 = Clock::now();
      cube.draw(r.w, r.h, static_cast<float>(i) / 60.0f);
      glFinish();
      const double d = ms_since(t0);
      const auto t1 = Clock::now();
      glReadPixels(0, 0, r.w, r.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
      const double rd = ms_since(t1);
      if (i >= warmup) { draw_ms.push_back(d); read_ms.push_back(rd); }
    }
    char key[64];
    std::snprintf(key, sizeof key, "stages.%dx%d.draw_finish", r.w, r.h);
    report(key, draw_ms);
    std::snprintf(key, sizeof key, "stages.%dx%d.readpixels", r.w, r.h);
    report(key, read_ms);
    tg.destroy();
  }

  // ---- frame: the whole app frame, at three window sizes (windows are not high-DPI: pixels == points) ----
  for (const Res &r : kRes) {
    SDL_SetWindowSize(window, r.w, r.h);
    SDL_SyncWindow(window);
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    char key[64];
    if (native) {
      for (int variant = 0; variant < 2; variant++) {  // 0: draw + swap, 1: plus a read-back
        std::vector<double> ft;
        for (int i = 0; i < warmup + frames; i++) {
          const auto t0 = Clock::now();
          glBindFramebuffer(GL_FRAMEBUFFER, 0);
          cube.draw(w, h, static_cast<float>(i) / 60.0f);
          if (variant == 1) glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
          sdl.swap();
          glFinish();
          if (i >= warmup) ft.push_back(ms_since(t0));
        }
        std::snprintf(key, sizeof key, "frame.%dx%d.%s", w, h, variant ? "native_readback" : "native");
        report(key, ft);
      }
    } else {
      Target tg;
      tg.make(w, h);
      SDL_Texture *tex = SDL_CreateTexture(renderer2d, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
      std::vector<double> ft, tail, up, pres, nopres;
      for (int i = 0; i < warmup + frames; i++) {
        const auto t0 = Clock::now();
        glBindFramebuffer(GL_FRAMEBUFFER, tg.fbo);
        cube.draw(w, h, static_cast<float>(i) / 60.0f);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        const auto t1 = Clock::now();
        SDL_UpdateTexture(tex, nullptr, px.data(), w * 4);
        SDL_SetRenderDrawColor(renderer2d, 0, 0, 0, 255);
        SDL_RenderClear(renderer2d);
        SDL_RenderTextureRotated(renderer2d, tex, nullptr, nullptr, 0.0, nullptr, SDL_FLIP_VERTICAL);
        const auto t2 = Clock::now();
        SDL_RenderPresent(renderer2d);
        if (i >= warmup) { ft.push_back(ms_since(t0)); tail.push_back(ms_since(t1)); up.push_back(std::chrono::duration<double, std::milli>(t2 - t1).count()); const double pr = ms_since(t2); pres.push_back(pr); nopres.push_back(ms_since(t0) - pr); }
      }
      std::snprintf(key, sizeof key, "frame.%dx%d.zink", w, h);
      report(key, ft);
      std::snprintf(key, sizeof key, "frame.%dx%d.zink_upload_present_part", w, h);
      report(key, tail);
      std::snprintf(key, sizeof key, "frame.%dx%d.zink_upload_and_queue", w, h);
      report(key, up);
      std::snprintf(key, sizeof key, "frame.%dx%d.zink_renderpresent", w, h);
      report(key, pres);
      std::snprintf(key, sizeof key, "frame.%dx%d.zink_without_renderpresent", w, h);
      report(key, nopres);
      {  // baseline: the same SDL upload + present with no GL work at all (what SDL's renderer costs by itself)
        std::vector<double> base;
        for (int i = 0; i < warmup + frames; i++) {
          const auto t0 = Clock::now();
          SDL_UpdateTexture(tex, nullptr, px.data(), w * 4);
          SDL_RenderClear(renderer2d);
          SDL_RenderTexture(renderer2d, tex, nullptr, nullptr);
          SDL_RenderPresent(renderer2d);
          if (i >= warmup) base.push_back(ms_since(t0));
        }
        std::snprintf(key, sizeof key, "frame.%dx%d.sdl_upload_present_baseline_no_gl", w, h);
        report(key, base);
      }
      SDL_DestroyTexture(tex);
      tg.destroy();
    }
  }

  // ---- draws: many small draws per frame (640x400 FBO) ----
  {
    Target tg;
    tg.make(640, 400);
    const int n = 5000;
    std::vector<double> ft;
    for (int i = 0; i < 5 + 30; i++) {
      glBindFramebuffer(GL_FRAMEBUFFER, tg.fbo);
      glViewport(0, 0, 640, 400);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glEnable(GL_DEPTH_TEST);
      glUseProgram(cube.prog);
      glBindVertexArray(cube.vao);
      const auto t0 = Clock::now();
      for (int d = 0; d < n; d++) {
        const float a = static_cast<float>(d) * 0.01f;
        const Mat4 m = mul(translate(std::sin(a) * 0.5f, std::cos(a) * 0.5f, -8.0f), rotate_y(a));
        const Mat4 mvp = mul(perspective(0.9f, 1.6f, 0.1f, 50.0f), m);
        glUniformMatrix4fv(cube.uMvp, 1, GL_FALSE, mvp.m);
        glUniformMatrix4fv(cube.uModel, 1, GL_FALSE, m.m);
        glDrawElements(GL_TRIANGLES, cube.count, GL_UNSIGNED_SHORT, nullptr);
      }
      glFinish();
      if (i >= 5) ft.push_back(ms_since(t0));
    }
    report("draws.5000_cubes_640x400", ft);
    const Stats s = stats(ft);
    std::printf("bench.draws.draws_per_second=%.0f\n", n / (s.median / 1000.0));
    tg.destroy();
  }

  // ---- fill: full-screen heavy fragment shader at 1920x1200 ----
  {
    Target tg;
    tg.make(1920, 1200);
    GLuint heavy = program(kHeavyVs, kHeavyFs);
    const GLint uSeed = glGetUniformLocation(heavy, "uSeed");
    std::vector<double> ft;
    for (int i = 0; i < 5 + 30; i++) {
      glBindFramebuffer(GL_FRAMEBUFFER, tg.fbo);
      glViewport(0, 0, 1920, 1200);
      glDisable(GL_DEPTH_TEST);
      glUseProgram(heavy);
      glUniform1f(uSeed, 0.1f + static_cast<float>(i) * 0.001f);
      glBindVertexArray(empty_vao);
      const auto t0 = Clock::now();
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glFinish();
      if (i >= 5) ft.push_back(ms_since(t0));
    }
    report("fill.heavy_1920x1200", ft);
    const Stats s = stats(ft);
    std::printf("bench.fill.megapixels_per_second=%.0f\n", 1920.0 * 1200.0 / 1e6 / (s.median / 1000.0));
    glDeleteProgram(heavy);
    tg.destroy();
  }

  const GLenum err = glGetError();
  if (err != GL_NO_ERROR) std::printf("bench.glGetError=0x%x\n", err);
  if (native) sdl.destroy();
  else {
    egl.destroy();
    SDL_DestroyRenderer(renderer2d);
    SDL_DestroyWindow(window);
  }
  SDL_Quit();
  return 0;
}
