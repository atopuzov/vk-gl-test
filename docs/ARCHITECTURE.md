# Architecture: how a frame gets from OpenGL to the screen

The app calls ordinary desktop OpenGL 3.3 core. In the Zink variants (sections 1 to 5) there is no Apple OpenGL
and no `libGL` involved: Mesa's **Zink** turns GL into Vulkan, a Metal-backed Vulkan driver (**MoltenVK** or **KosmicKrisp**) turns Vulkan
into Metal, and **SDL3** only provides the window and shows the finished image.

Facts below are from `app/main.cpp`, `app/glctx/`, the build scripts, and runtime checks on the test machine (Apple M4
Pro, macOS 27.0.1): the list of loaded libraries was taken with `DYLD_PRINT_LIBRARIES`, and SDL's renderer
and video driver (`metal`, `cocoa`) with a small throwaway program. Diagrams are Mermaid (GitHub renders
them); they were not render-checked locally because no Mermaid renderer was installed here.

## 1. Component stack

```mermaid
flowchart TB
    app["vk-gl-test app<br/>app/main.cpp"]
    sdl["libSDL3<br/>window, events, 2D renderer"]
    egl["libEGL<br/>Mesa EGL, surfaceless platform"]
    gal["libgallium<br/>Mesa GL implementation + Zink"]
    ldr["libvulkan<br/>Khronos Vulkan loader"]
    mvk["libMoltenVK<br/>variant: moltenvk"]
    kk["libvulkan_kosmickrisp<br/>variant: kosmickrisp"]
    metal["Metal.framework"]
    gpu["Apple GPU"]
    cocoa["Cocoa window"]

    app -->|"window, present"| sdl
    app -->|"eglGetProcAddress, context"| egl
    egl --> gal
    gal -->|"dlopen @rpath/libvulkan.1.dylib"| ldr
    ldr -->|"ICD json: VK_DRIVER_FILES"| mvk
    ldr -->|"ICD json: VK_DRIVER_FILES"| kk
    mvk --> metal
    kk --> metal
    sdl -->|"Metal renderer"| metal
    sdl --> cocoa
    metal --> gpu
```

Two independent users of Metal coexist in the process: the Vulkan driver (renders the cube) and SDL's own
Metal renderer (draws the result into the window). They share nothing except the GPU.

### What each library does

| Library | Role | Built from / by | Links (besides system libs) |
|---|---|---|---|
| `libSDL3` | Window, event loop, and a 2D `SDL_Renderer` (Metal backend on this machine) that shows the pixels. Its own GL support is **not used**. | SDL `release-3.4.20`, `deps/scripts/build_sdl.sh` | none |
| `libEGL` | Mesa's EGL front-end. We use the **surfaceless** platform: a GL context with no window. Exports the `egl*` functions (44) and nothing `gl*`. | Mesa 26.3.1, `build_mesa.sh` | `libgallium` |
| `libgallium` | The OpenGL implementation (state tracking, GLSL compiler, the GL dispatch) plus the **Zink** driver that emits Vulkan. It exports no `gl*` symbols either. At runtime it `dlopen`s `@rpath/libvulkan.1.dylib`. | Mesa 26.3.1, `build_mesa.sh` | none (Vulkan is loaded dynamically) |
| `libvulkan` | The Khronos Vulkan loader. Reads the ICD manifest chosen by `VK_DRIVER_FILES` and loads the driver named in it. | Vulkan-Loader `vulkan-sdk-1.4.363.0`, `build_vulkan_loader.sh` | none |
| `libMoltenVK` | Vulkan on Metal (variant `moltenvk`). Translates SPIR-V to MSL through SPIRV-Cross. Needs the local `nullDescriptor` patch for Zink. | MoltenVK `v1.4.2`, `build_moltenvk.sh` | none |
| `libvulkan_kosmickrisp` | Vulkan on Metal 4 (variant `kosmickrisp`; arm64, macOS 26+). Compiles NIR to MSL directly. | Mesa 26.3.1 (`KOSMICKRISP=1`), `build_mesa.sh` | none |

`libGLESv2` is also installed in the prebuilt tree but is not copied into the app bundle or used.
The host LLVM/clang toolchain used to build KosmicKrisp is a build tool only and is not part of the runtime
(see the main README, "Isolation").

## 2. One frame

The cube is drawn on the GPU into an off-screen framebuffer, copied back to CPU memory, uploaded as an SDL
texture, and drawn into the window by SDL. This costs a GPU-to-CPU copy per frame; it exists because Mesa has
no Cocoa window-system path for GL (see section 3).

```mermaid
sequenceDiagram
    participant App as app main loop
    participant GL as GL calls via EGL ctx
    participant Z as Zink in libgallium
    participant VK as Vulkan driver
    participant SDL as SDL renderer Metal

    App->>App: SDL_PollEvent, SDL_GetWindowSizeInPixels
    App->>GL: resize FBO if the window changed
    App->>GL: glUniform*, glDrawElements into FBO
    GL->>Z: GL state and draw
    Z->>VK: Vulkan commands
    VK->>VK: Metal render on GPU
    App->>GL: glReadPixels RGBA8
    GL->>Z: read back
    Z->>VK: copy image to host memory
    VK-->>App: pixels in std::vector
    App->>SDL: SDL_UpdateTexture streaming texture
    App->>SDL: SDL_RenderTextureRotated with vertical flip
    App->>SDL: SDL_RenderPresent
```

The vertical flip exists because `glReadPixels` returns rows bottom-up while SDL expects top-down.

## 3. How OpenGL is resolved in the Zink variants (not through SDL)

The app makes **no `SDL_GL_*` calls** (checked: zero occurrences in `app/main.cpp`). Every GL function pointer
comes from `eglGetProcAddress`, and the context is created with EGL, not SDL.

```mermaid
flowchart LR
    subgraph notused["Not used: SDL GL path"]
        s1["SDL_GL_CreateContext"] --> s2["Cocoa backend"]
        s2 --> s3["Apple OpenGL<br/>NSOpenGL, not Mesa"]
    end
    subgraph used["Used: EGL path"]
        e1["eglGetPlatformDisplayEXT<br/>EGL_PLATFORM_SURFACELESS_MESA"] --> e2["eglCreateContext<br/>OpenGL 3.3 core"]
        e2 --> e3["eglMakeCurrent<br/>no surface"]
        e3 --> e4["eglGetProcAddress for each gl* name"]
        e4 --> e5["function pointers into<br/>Mesa libgallium"]
    end
```

Why this shape:
- SDL's Cocoa backend creates GL contexts through Apple's own OpenGL (NSOpenGL), so its GL API does not
  give us a Mesa/Zink context. (I did not try to route SDL's optional EGL support to Mesa; the surfaceless
  path worked, so there was no reason to.)
- Mesa has no Cocoa window-system path for GL. The only platforms that exist here are X11 (needs XQuartz) and
  **surfaceless**, so GL draws into an FBO and the image is shown some other way (SDL).
- `libEGL` and `libgallium` export no `gl*` symbols (checked with `nm -gU`), and no `libGL` is built, so the
  functions cannot be linked normally. `eglGetProcAddress` is the only way to reach them. The GLAD loader
  (`third_party/glad`) turns that into ordinary `glDrawElements(...)`-style calls; see section 5.

## 4. Startup and driver selection

```mermaid
sequenceDiagram
    participant App as app main
    participant Env as environment
    participant EGL as libEGL
    participant Gal as libgallium
    participant Ldr as libvulkan loader
    participant Drv as Vulkan driver

    App->>Env: SDL_Init, then glctx configure_environment
    Note over Env: MESA_LOADER_DRIVER_OVERRIDE=zink<br/>VK_DRIVER_FILES=exe dir/etc/vulkan/icd.d/ICD.json<br/>MESA_GL_VERSION_OVERRIDE=3.3FC<br/>MESA_GLSL_VERSION_OVERRIDE=330<br/>variables only set if not already set
    App->>EGL: glctx Context create: eglInitialize on the surfaceless display
    EGL->>Gal: create DRI screen for Zink
    Note over EGL,Gal: Local Mesa patch: with no DRM device, fall back to Zink on the real GPU
    Gal->>Ldr: dlopen @rpath/libvulkan.1.dylib
    Ldr->>Env: read VK_DRIVER_FILES
    Ldr->>Drv: load library_path from the ICD json<br/>../../../lib/driver.dylib
    Gal->>Drv: create instance, pick the GPU
    App->>EGL: eglCreateContext 3.3 core, eglMakeCurrent
    App->>App: gladLoadGL with eglGetProcAddress loads the GL functions
    App->>App: create SDL window and renderer, start the frame loop
```

Details that make this work:
- **Order matters.** The environment is set after `SDL_Init` (the base path is needed) but before
  `eglInitialize`, because Mesa and the loader read their variables then.
- **Relocatable runtime.** The build assembles `bin/lib` (all dylibs) and `bin/etc/vulkan/icd.d` (one ICD
  json) next to the executable. The executable's rpath is `@executable_path/lib`; `libgallium` has
  `@loader_path` as its rpath, which is how its `dlopen("@rpath/libvulkan.1.dylib")` finds the loader in the
  same directory. The ICD json's `library_path` is relative (`../../../lib/...`) to the json's own directory.
- **Variant = ICD choice.** The two variants differ only in which driver library and ICD json are bundled and
  which `APP_VK_ICD_JSON` is compiled in; the app code is the same.
- **GL version.** Natively Zink gives GL 2.1 on both drivers, so the app sets
  `MESA_GL_VERSION_OVERRIDE=3.3FC` to get a 3.3 core context. This bypasses Mesa's check without adding
  features: see `OBSERVATIONS.md` for what does and does not work.
- **Local patches** the stack depends on: Mesa (surfaceless EGL without DRM, all variants) and MoltenVK
  (`nullDescriptor`, MoltenVK variant). See `../deps/patches/README.md`.

## 5. Context creation, profiles and function loading (`app/glctx`)

Everything SDL would normally do for OpenGL (`SDL_GL_SetAttribute`, `SDL_GL_CreateContext`,
`SDL_GL_GetProcAddress`) is done by a small static library, `glctx`, which does not depend on SDL:

| File | What it does |
|---|---|
| `app/glctx/runtime_env.h/.cpp` | `configure_environment(EnvConfig)`: sets `MESA_LOADER_DRIVER_OVERRIDE=zink`, `VK_DRIVER_FILES`, the optional GL/GLSL version overrides and the MoltenVK log level. Never overwrites a variable the user already set. Must run before the context is created. |
| `app/glctx/gl_context.h/.cpp` | `Context::create(Config, error)`: surfaceless EGL display, `eglBindAPI(EGL_OPENGL_API)`, config, context with the requested version/profile, `eglMakeCurrent`, then `gladLoadGL`. `info()` returns vendor, renderer, version and GLSL strings; `is_zink()` checks the renderer. EGL types stay inside the `.cpp`. |
| `third_party/glad/` | The GLAD2 loader, generated for OpenGL 4.1 core + `GL_KHR_debug` by `deps/scripts/gen_glad.sh` and committed (see `third_party/README.md`). |

```mermaid
flowchart TD
    a["configure_environment<br/>Zink, ICD json, version override"] --> b["eglGetPlatformDisplayEXT<br/>EGL_PLATFORM_SURFACELESS_MESA"]
    b --> c["eglInitialize"]
    c --> d["eglBindAPI EGL_OPENGL_API"]
    d --> e["eglChooseConfig<br/>pbuffer bit, OpenGL bit"]
    e --> f["eglCreateContext<br/>major, minor, profile mask, debug"]
    f --> g["eglMakeCurrent<br/>no surface"]
    g --> h["gladLoadGL with eglGetProcAddress"]
    h --> i["read GL_VENDOR, GL_RENDERER, GL_VERSION<br/>check for zink"]
    i --> j["app renders into its own FBO"]
```

Usage (from `app/main.cpp`):

```cpp
glctx::configure_environment(env);      // before anything touches Mesa or Vulkan
glctx::Context gl;
glctx::Config config;                   // defaults: OpenGL 3.3, core profile, no debug
std::string error;
if (!gl.create(config, error)) { /* report error */ }
// from here on, plain gl* calls work (glad.h), on this thread
```

### Setting version and profile (the SDL attributes, mapped)

| With SDL's GL API | Here |
|---|---|
| `SDL_GL_CONTEXT_MAJOR_VERSION` / `MINOR_VERSION` | `Config::major` / `Config::minor` (EGL `EGL_CONTEXT_MAJOR/MINOR_VERSION`) |
| `SDL_GL_CONTEXT_PROFILE_MASK` (core/compat) | `Config::core_profile` (EGL `EGL_CONTEXT_OPENGL_PROFILE_MASK`; only used for 3.0+) |
| `SDL_GL_CONTEXT_FLAGS` debug | `Config::debug` (EGL `EGL_CONTEXT_OPENGL_DEBUG`). Only the flag is requested; no debug callback is installed yet. |
| `SDL_GL_RED_SIZE`, `DEPTH_SIZE`, ... | Not applicable: there is no window framebuffer. The app picks formats on its FBO (`GL_RGBA8` colour, `GL_DEPTH_COMPONENT24`). |
| `SDL_GL_MULTISAMPLEBUFFERS` / `SAMPLES` | Not implemented. Would be a multisampled renderbuffer plus a resolve blit. |
| `SDL_GL_FRAMEBUFFER_SRGB_CAPABLE` | Not implemented. Would be an sRGB FBO format. |
| `SDL_GL_SetSwapInterval` (vsync) | Not applicable to GL. Vsync is a property of SDL's 2D renderer; not set by the app yet. |
| `SDL_GL_SwapWindow` | Not applicable. A frame ends with `glReadPixels` and `SDL_RenderPresent` (section 2). |
| `SDL_GL_GetProcAddress` | `gladLoadGL(eglGetProcAddress)` |
| `SDL_GL_MakeCurrent` (per thread) | `eglMakeCurrent`; `Context::create` makes the context current on the calling thread. The app calls GL only from its main thread. |

The requested version is a **request that Mesa may refuse**: natively Zink only offers 2.1 here, and the app
gets 3.3 core only because the environment sets `MESA_GL_VERSION_OVERRIDE=3.3FC`. See `OBSERVATIONS.md`.

### Why a loader (GLAD), and what it does here

Without libGL there is nothing to link GL functions from, so something must call `eglGetProcAddress` for
each one. The first version of the app had a hand-written table of about 40 functions; GLAD replaces it with
generated code for the whole OpenGL 4.1 core API.
- `gladLoadGL(loadfunc)` accepts any function-pointer resolver, so `eglGetProcAddress` plugs in directly.
- It loads functions **only up to the version the context reports** (checked in the generated
  `third_party/glad/src/gl.c`: each version's loader returns early if that version flag is off). With
  `MESA_GL_VERSION_OVERRIDE=3.3FC` only GL 3.3 and lower are loaded. The `GLAD_GL_VERSION_x_y` and
  `GLAD_GL_<extension>` flags tell you what was resolved. Resolved does not mean working: the override can
  report a version whose features the driver lacks (see `OBSERVATIONS.md`).
- GLEW was not considered a fit: it is built around linking a system `libGL`, and I did not verify an EGL
  mode on macOS.
- To change the API level or add extensions, edit `deps/scripts/gen_glad.sh`, re-run it, and commit the
  output. Output is reproducible (byte-identical on re-generation, from the specs bundled with the pinned
  glad2 release).
- `tests/gl_probe.c` deliberately keeps its own tiny hand-written loader so it stays dependency-free. The
  feature sweep, by contrast, uses `glctx` and GLAD (and so also covers the native backend).

## 6. The native OpenGL variant (Apple's GL through SDL)

For comparison there is a variant with no Mesa and no Vulkan at all. It is the conventional SDL/OpenGL setup,
implemented in `app/glctx/sdl_gl_context.{h,cpp}` (`glctx::SdlContext`):

```mermaid
flowchart LR
    app["app main loop"] --> sdlc["glctx SdlContext<br/>SDL_GL_SetAttribute, SDL_CreateWindow"]
    sdlc --> sdl["libSDL3"]
    sdl --> cgl["Apple OpenGL<br/>NSOpenGL / CGL"]
    cgl --> metal["Metal"]
    metal --> gpu["Apple GPU"]
    sdlc -->|"gladLoadGL with SDL_GL_GetProcAddress"| gl["gl* functions"]
    app -->|"renders into the window framebuffer"| gl
    app -->|"SDL_GL_SwapWindow"| sdl
```

It differs from the Zink variants in a few ways: the window is created with `SDL_WINDOW_OPENGL` and a 24-bit
depth buffer (`SDL_GL_DEPTH_SIZE`); the app draws into framebuffer 0 instead of an FBO; there is no readback
and no SDL 2D renderer; vsync is `SDL_GL_SetSwapInterval(1)`. Requesting core 3.3 makes macOS return its
newest core profile, 4.1 (`GL_VERSION "4.1 Metal - 91.7"`). The runtime bundle holds only `libSDL3`.
`tests/gl_sweep.cpp --native` uses the same class with a hidden window to run the feature sweep on it.

## 7. Bundle layout (what `build/<variant>/` contains)

```text
vk-gl-test-<variant>            executable, rpath @executable_path/lib
lib/
  libSDL3.0.dylib               (+ symlinks)
  libEGL.1.dylib
  libgallium-26.3.1.dylib
  libvulkan.1.4.363.dylib       (+ symlinks)
  libMoltenVK.1.4.2.dylib       moltenvk variants only
  (native variants: only libSDL3 is bundled; there is no etc/)
  libvulkan_kosmickrisp.dylib   kosmickrisp variant only
etc/vulkan/icd.d/
  MoltenVK_icd.json | kosmickrisp_mesa_icd.aarch64.json
```

The build target `verify-isolated` checks that none of these link anything outside the system and the bundle.
