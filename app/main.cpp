// Rotating lit cube rendered with modern OpenGL (3.3 core). Two backends, chosen at build time:
//  - Zink (default): Mesa Zink on a Metal-backed Vulkan driver. Mesa has no Cocoa window-system path, so GL
//    renders into an FBO on a surfaceless EGL context (see glctx/) and the pixels are presented through an
//    SDL texture.
//  - Native (APP_NATIVE_GL): Apple's own OpenGL through SDL's GL API; renders straight into the window.
#include <SDL3/SDL.h>
#include <glad/gl.h>

#ifdef APP_NATIVE_GL
#include "glctx/sdl_gl_context.h"
#else
#include "glctx/gl_context.h"
#include "glctx/runtime_env.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if !defined(APP_NATIVE_GL) && !defined(APP_VK_ICD_JSON)
#error "APP_VK_ICD_JSON must be defined by the build (e.g. MoltenVK_icd.json)"
#endif
#ifndef APP_VARIANT
#define APP_VARIANT "unknown"
#endif

// ---- tiny column-major 4x4 matrix helpers ----
struct Mat4 {
  float m[16];
};
static Mat4 identity() {
  Mat4 r{};
  r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
  return r;
}
static Mat4 mul(const Mat4 &a, const Mat4 &b) {
  Mat4 r{};
  for (int c = 0; c < 4; c++)
    for (int row = 0; row < 4; row++) {
      float s = 0;
      for (int k = 0; k < 4; k++)
        s += a.m[k * 4 + row] * b.m[c * 4 + k];
      r.m[c * 4 + row] = s;
    }
  return r;
}
static Mat4 perspective(float fovy, float aspect, float zn, float zf) {
  const float f = 1.0f / std::tan(fovy * 0.5f);
  Mat4 r{};
  r.m[0] = f / aspect;
  r.m[5] = f;
  r.m[10] = (zf + zn) / (zn - zf);
  r.m[11] = -1.0f;
  r.m[14] = (2.0f * zf * zn) / (zn - zf);
  return r;
}
static Mat4 translate(float x, float y, float z) {
  Mat4 r = identity();
  r.m[12] = x;
  r.m[13] = y;
  r.m[14] = z;
  return r;
}
static Mat4 rotate_y(float a) {
  Mat4 r = identity();
  r.m[0] = std::cos(a);
  r.m[8] = std::sin(a);
  r.m[2] = -std::sin(a);
  r.m[10] = std::cos(a);
  return r;
}
static Mat4 rotate_x(float a) {
  Mat4 r = identity();
  r.m[5] = std::cos(a);
  r.m[9] = -std::sin(a);
  r.m[6] = std::sin(a);
  r.m[10] = std::cos(a);
  return r;
}

// ---- shaders ----
static const char *kVertexShader = R"(#version 330 core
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

static const char *kFragmentShader = R"(#version 330 core
in vec3 vNormal;
in vec3 vColor;
uniform vec3 uLightDir;
out vec4 oColor;
void main() {
  float d = max(dot(normalize(vNormal), normalize(uLightDir)), 0.0);
  oColor = vec4(vColor * (0.25 + 0.75 * d), 1.0);
}
)";

static GLuint compile(GLenum type, const char *src) {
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

static GLuint make_program() {
  GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader);
  GLuint fs = compile(GL_FRAGMENT_SHADER, kFragmentShader);
  GLuint p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    std::fprintf(stderr, "program link failed: %s\n", log);
    std::exit(1);
  }
  glDeleteShader(vs);
  glDeleteShader(fs);
  return p;
}

#ifndef APP_NATIVE_GL
// ---- render target ----
struct Target {
  GLuint fbo = 0, color = 0, depth = 0;
  int w = 0, h = 0;
};
static void make_target(Target &t, int w, int h) {
  if (t.fbo) {
    glDeleteFramebuffers(1, &t.fbo);
    glDeleteRenderbuffers(1, &t.color);
    glDeleteRenderbuffers(1, &t.depth);
  }
  t.w = w;
  t.h = h;
  glGenFramebuffers(1, &t.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glGenRenderbuffers(1, &t.color);
  glBindRenderbuffer(GL_RENDERBUFFER, t.color);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.color);
  glGenRenderbuffers(1, &t.depth);
  glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    std::fprintf(stderr, "framebuffer incomplete\n");
    std::exit(1);
  }
}
#endif

int main(int argc, char **argv) {
  int maxFrames = -1;
  const char *screenshot = nullptr;
  bool hidden = false;
  bool noCull = false, frontCw = false, cullFront = false, lifecycle = false;
  // With --frames (deterministic test mode) the window is not high-DPI, so screenshots have the same size
  // (960x600) on every display and can be compared byte for byte.
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) maxFrames = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--screenshot") && i + 1 < argc) screenshot = argv[++i];
    else if (!std::strcmp(argv[i], "--hidden")) hidden = true;
    else if (!std::strcmp(argv[i], "--lifecycle")) lifecycle = true;
    else if (!std::strcmp(argv[i], "--no-cull")) noCull = true;
    else if (!std::strcmp(argv[i], "--front-cw")) frontCw = true;
    else if (!std::strcmp(argv[i], "--cull-front")) cullFront = true;
    else {
      std::fprintf(stderr, "usage: %s [--frames N] [--screenshot out.bmp] [--hidden] [--no-cull] [--lifecycle]\n", argv[0]);
      return 2;
    }
  }

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }

#ifdef APP_NATIVE_GL
  glctx::SdlContext gl;
  glctx::Config gl_config;  // OpenGL 3.3 core (macOS returns its newest core profile, 4.1)
  std::string gl_error;
  if (!gl.create(gl_config, "vk-gl-test (" APP_VARIANT ")", 960, 600,
                 SDL_WINDOW_RESIZABLE | (maxFrames >= 0 ? 0 : SDL_WINDOW_HIGH_PIXEL_DENSITY) | (hidden ? SDL_WINDOW_HIDDEN : 0), gl_error)) {
    std::fprintf(stderr, "OpenGL context creation failed: %s\n", gl_error.c_str());
    return 1;
  }
  SDL_Window *window = gl.window();
  gl.set_vsync(true);
  const glctx::Info &info = gl.info();
  std::printf("variant     : %s\nGL_VENDOR   : %s\nGL_RENDERER : %s\nGL_VERSION  : %s\nGLSL        : %s\n",
              APP_VARIANT, info.vendor.c_str(), info.renderer.c_str(), info.version.c_str(), info.glsl.c_str());
#else
  glctx::EnvConfig env;
  if (const char *base = SDL_GetBasePath()) env.base_dir = base;
  env.icd_manifest = APP_VK_ICD_JSON;
#ifdef APP_GL_VERSION_OVERRIDE
  env.gl_version_override = APP_GL_VERSION_OVERRIDE;
  env.glsl_version_override = "330";
#endif
#ifdef APP_QUIET_VULKAN_DRIVER
  env.quiet_vulkan_driver = true;
#endif
  glctx::configure_environment(env);

  glctx::Context gl;
  glctx::Config gl_config;  // OpenGL 3.3 core
  std::string gl_error;
  if (!gl.create(gl_config, gl_error)) {
    std::fprintf(stderr, "OpenGL context creation failed: %s\n", gl_error.c_str());
    return 1;
  }
  const glctx::Info &info = gl.info();
  std::printf("variant     : %s\nGL_VENDOR   : %s\nGL_RENDERER : %s\nGL_VERSION  : %s\nGLSL        : %s\n",
              APP_VARIANT, info.vendor.c_str(), info.renderer.c_str(), info.version.c_str(),
              info.glsl.c_str());
  if (!gl.is_zink()) {
    std::fprintf(stderr, "error: GL is not provided by Zink\n");
    return 1;
  }

  SDL_Window *window = SDL_CreateWindow("vk-gl-test (" APP_VARIANT ")", 960, 600,
                                        SDL_WINDOW_RESIZABLE | (maxFrames >= 0 ? 0 : SDL_WINDOW_HIGH_PIXEL_DENSITY) |
                                            (hidden ? SDL_WINDOW_HIDDEN : 0));
  SDL_Renderer *renderer2d = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
  if (!renderer2d) {
    std::fprintf(stderr, "SDL window/renderer failed: %s\n", SDL_GetError());
    return 1;
  }
#endif

  // cube: 24 vertices (position, normal, color)
  struct V {
    float p[3], n[3], c[3];
  };
  const float faces[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
  const float colors[6][3] = {{0.9f, 0.3f, 0.3f}, {0.3f, 0.9f, 0.3f}, {0.3f, 0.4f, 0.9f},
                              {0.9f, 0.8f, 0.2f}, {0.8f, 0.3f, 0.9f}, {0.2f, 0.8f, 0.8f}};
  std::vector<V> verts;
  std::vector<unsigned short> idx;
  for (int f = 0; f < 6; f++) {
    const float *n = faces[f];
    float u[3], v[3];  // two tangent axes
    if (n[0] != 0) { u[0] = 0; u[1] = 1; u[2] = 0; v[0] = 0; v[1] = 0; v[2] = 1; }
    else if (n[1] != 0) { u[0] = 1; u[1] = 0; u[2] = 0; v[0] = 0; v[1] = 0; v[2] = 1; }
    else { u[0] = 1; u[1] = 0; u[2] = 0; v[0] = 0; v[1] = 1; v[2] = 0; }
    const int su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
    const unsigned short base = static_cast<unsigned short>(verts.size());
    for (int k = 0; k < 4; k++) {
      V vert;
      for (int a = 0; a < 3; a++) {
        vert.p[a] = n[a] + su[k] * u[a] + sv[k] * v[a];
        vert.n[a] = n[a];
        vert.c[a] = colors[f][a];
      }
      verts.push_back(vert);
    }
    // wind counter-clockwise when viewed from outside (flip for faces whose tangents are left-handed)
    float cr = (u[1] * v[2] - u[2] * v[1]) * n[0] + (u[2] * v[0] - u[0] * v[2]) * n[1] +
               (u[0] * v[1] - u[1] * v[0]) * n[2];
    const unsigned short ccw[6] = {0, 1, 2, 0, 2, 3}, cw[6] = {0, 2, 1, 0, 3, 2};
    for (int k = 0; k < 6; k++) idx.push_back(base + (cr > 0 ? ccw[k] : cw[k]));
  }

  GLuint vao, vbo, ebo;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &vbo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(V)), verts.data(),
               GL_STATIC_DRAW);
  glGenBuffers(1, &ebo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(unsigned short)),
               idx.data(), GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, p)));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, n)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(V), reinterpret_cast<void *>(offsetof(V, c)));
  glEnableVertexAttribArray(2);

  GLuint prog = make_program();
  const GLint uMvp = glGetUniformLocation(prog, "uMvp");
  const GLint uModel = glGetUniformLocation(prog, "uModel");
  const GLint uLight = glGetUniformLocation(prog, "uLightDir");

#ifndef APP_NATIVE_GL
  Target target;
  SDL_Texture *tex = nullptr;
#endif
  std::vector<unsigned char> pixels;
  // --lifecycle: a scripted window-lifecycle test (resize, minimise/restore, fullscreen). After each step the
  // app waits, then checks that the render target follows the window's pixel size and that the cube is drawn
  // and centred, and prints "lifecycle.<n>.<step>=ok|FAIL (...)". Needs a visible window.
  struct LcStep { const char *name; int kind; int w, h; Uint64 wait_ms; };
  const LcStep lc_steps[] = {{"initial", 0, 0, 0, 400},       {"resize_640x400", 1, 640, 400, 500},
                             {"resize_1280x800", 1, 1280, 800, 500}, {"resize_960x600", 1, 960, 600, 500},
                             {"minimize", 2, 0, 0, 1000},       {"restore", 3, 0, 0, 1000},
                             {"fullscreen_on", 4, 0, 0, 3000},  {"fullscreen_off", 5, 0, 0, 3000},
                             {"resize_800x500", 1, 800, 500, 500}};
  const int lc_count = static_cast<int>(sizeof lc_steps / sizeof *lc_steps);
  int lc_index = 0, lc_frames = 0, lc_failures = 0;
  bool lc_applied = false;
  Uint64 lc_start = 0;
  const Uint64 lc_deadline = SDL_GetTicks() + 90000;
  auto lc_report = [&](bool rendered, int w, int h, const std::vector<unsigned char> &px, int target_w, int target_h) {
    const LcStep &st = lc_steps[lc_index];
    int ww = 0, wh = 0;
    SDL_GetWindowSize(window, &ww, &wh);
    const float density = SDL_GetWindowPixelDensity(window);
    const bool minimised = (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
    const bool fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    std::string problems;
    char detail[256];
    if (st.kind == 2) {  // minimised: nothing to draw; only the state is checked
      if (!minimised) problems += " window did not minimise;";
      std::snprintf(detail, sizeof detail, "minimised=%d, rendering %s (window %dx%d points, pixels %dx%d)", minimised ? 1 : 0,
                    rendered ? "continued" : "paused", ww, wh, w, h);
    } else {
      if (!rendered) problems += " nothing rendered;";
      if (st.kind == 1 && !fullscreen && (ww != st.w || wh != st.h)) problems += " window size is not the requested size;";
      if (st.kind == 4 && !fullscreen) problems += " not fullscreen;";
      if (st.kind == 5 && fullscreen) problems += " still fullscreen;";
      if (rendered && (target_w != w || target_h != h)) problems += " render target does not match the window pixel size;";
      if (rendered && std::abs(static_cast<float>(ww) * density - static_cast<float>(w)) > 1.5f) problems += " pixel size is not points*density;";
      // find the bounding box of everything that is not the clear colour (20,23,31)
      int x0 = w, x1 = -1, y0 = h, y1 = -1;
      long covered = 0;
      if (rendered) {
        for (int y = 0; y < h; y++)
          for (int x = 0; x < w; x++) {
            const unsigned char *p = &px[(static_cast<size_t>(y) * w + x) * 4];
            if (std::abs(p[0] - 20) > 3 || std::abs(p[1] - 23) > 3 || std::abs(p[2] - 31) > 3) {
              covered++;
              x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
          }
        if (covered < static_cast<long>(w) * h / 100) problems += " cube not drawn (almost blank);";
        else {
          const float cx = 0.5f * (x0 + x1) / w, cy = 0.5f * (y0 + y1) / h;
          if (std::fabs(cx - 0.5f) > 0.05f || std::fabs(cy - 0.5f) > 0.05f) problems += " cube not centred;";
        }
      }
      std::snprintf(detail, sizeof detail, "window %dx%d points x%.1f, pixels %dx%d, target %dx%d, cube covers %.0f%% centred at (%.2f,%.2f)",
                    ww, wh, density, w, h, target_w, target_h, w * h ? 100.0 * covered / (static_cast<double>(w) * h) : 0.0,
                    x1 >= 0 ? 0.5f * (x0 + x1) / w : -1.0f, y1 >= 0 ? 0.5f * (y0 + y1) / h : -1.0f);
    }
    const bool ok = problems.empty();
    if (!ok) lc_failures++;
    std::printf("lifecycle.%d.%s=%s (%s%s)\n", lc_index, st.name, ok ? "ok" : "FAIL", detail, problems.c_str());
    std::fflush(stdout);
    lc_index++;
    lc_applied = false;
  };

  bool running = true;
  int frame = 0;
  const Uint64 t0 = SDL_GetTicks();

  while (running) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE))
        running = false;
    }

    if (lifecycle) {
      if (lc_index >= lc_count || SDL_GetTicks() > lc_deadline) {
        if (lc_index < lc_count) { std::printf("lifecycle.timeout=FAIL (stopped at step %d)\n", lc_index); lc_failures++; }
        running = false;
        continue;
      }
      if (!lc_applied) {
        const LcStep &st = lc_steps[lc_index];
        switch (st.kind) {
          case 1: SDL_SetWindowSize(window, st.w, st.h); break;
          case 2: SDL_MinimizeWindow(window); break;
          case 3: SDL_RestoreWindow(window); break;
          case 4: SDL_SetWindowFullscreen(window, true); break;
          case 5: SDL_SetWindowFullscreen(window, false); break;
          default: break;
        }
        lc_applied = true;
        lc_start = SDL_GetTicks();
        lc_frames = 0;
      }
    }
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    const bool lc_due = lifecycle && lc_applied && SDL_GetTicks() - lc_start >= lc_steps[lc_index].wait_ms && lc_frames >= 10;
    if (w < 1 || h < 1) {
      if (lc_due) lc_report(false, w, h, pixels, 0, 0);
      SDL_Delay(16);
      continue;
    }
    lc_frames++;
#ifndef APP_NATIVE_GL
    if (w != target.w || h != target.h) {
      make_target(target, w, h);
      if (tex) SDL_DestroyTexture(tex);
      tex = SDL_CreateTexture(renderer2d, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
      pixels.assign(static_cast<size_t>(w) * h * 4, 0);
    }
#endif

    const float t = maxFrames >= 0 ? static_cast<float>(frame) / 60.0f
                                   : static_cast<float>(SDL_GetTicks() - t0) / 1000.0f;
#ifdef APP_NATIVE_GL
    glBindFramebuffer(GL_FRAMEBUFFER, 0);  // the window's own framebuffer
#else
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
#endif
    glViewport(0, 0, w, h);
    glEnable(GL_DEPTH_TEST);
    if (!noCull) glEnable(GL_CULL_FACE);
    glFrontFace(frontCw ? GL_CW : GL_CCW);
    glCullFace(cullFront ? GL_FRONT : GL_BACK);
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
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(idx.size()), GL_UNSIGNED_SHORT, nullptr);

#ifdef APP_NATIVE_GL
    // Only read the back buffer when a screenshot of the last frame is wanted.
    if (lc_due || (screenshot && maxFrames >= 0 && frame + 1 >= maxFrames)) {
      pixels.assign(static_cast<size_t>(w) * h * 4, 0);
      glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    }
    gl.swap();
#else
    // The read-back buffer, the FBO and the texture must all match the current pixel size (they are recreated
    // together above). If they ever diverge, fail loudly instead of writing past the end of the buffer.
    if (target.w != w || target.h != h || pixels.size() < static_cast<size_t>(w) * h * 4) {
      std::fprintf(stderr, "internal error: read-back buffer/target do not match the window (%dx%d window, %dx%d target, %zu bytes)\n",
                   w, h, target.w, target.h, pixels.size());
      return 1;
    }
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

    SDL_UpdateTexture(tex, nullptr, pixels.data(), w * 4);
    SDL_SetRenderDrawColor(renderer2d, 0, 0, 0, 255);
    SDL_RenderClear(renderer2d);
    SDL_RenderTextureRotated(renderer2d, tex, nullptr, nullptr, 0.0, nullptr, SDL_FLIP_VERTICAL);
    SDL_RenderPresent(renderer2d);
#endif

    if (lc_due) {
#ifdef APP_NATIVE_GL
      lc_report(true, w, h, pixels, w, h);
#else
      lc_report(true, w, h, pixels, target.w, target.h);
#endif
    }
    frame++;
    if (maxFrames >= 0 && frame >= maxFrames) {
      if (screenshot) {
        // glReadPixels is bottom-up; flip into a surface for saving
        SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
        if (s) {
          for (int y = 0; y < h; y++)
            std::memcpy(static_cast<unsigned char *>(s->pixels) + static_cast<size_t>(y) * s->pitch,
                        pixels.data() + static_cast<size_t>(h - 1 - y) * w * 4,
                        static_cast<size_t>(w) * 4);
          if (!SDL_SaveBMP(s, screenshot))
            std::fprintf(stderr, "SDL_SaveBMP failed: %s\n", SDL_GetError());
          else
            std::printf("saved %s (%dx%d)\n", screenshot, w, h);
          SDL_DestroySurface(s);
        }
      }
      running = false;
    }
  }

  std::printf("rendered %d frame(s)\n", frame);
  if (lifecycle) std::printf("lifecycle.result=%s (%d failure(s))\n", lc_failures ? "FAIL" : "ok", lc_failures);
#ifdef APP_NATIVE_GL
  gl.destroy();  // also destroys the window
#else
  gl.destroy();
  SDL_DestroyRenderer(renderer2d);
  SDL_DestroyWindow(window);
#endif
  SDL_Quit();
  return 0;
}
