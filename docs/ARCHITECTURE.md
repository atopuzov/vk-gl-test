# Architecture: how a frame gets from OpenGL to the screen

The app calls ordinary desktop OpenGL 3.3 core. There is no Apple OpenGL and no `libGL` involved: Mesa's
**Zink** turns GL into Vulkan, a Metal-backed Vulkan driver (**MoltenVK** or **KosmicKrisp**) turns Vulkan
into Metal, and **SDL3** only provides the window and shows the finished image.

Facts below are from `app/main.cpp`, the build scripts, and runtime checks on the test machine (Apple M4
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

## 3. How OpenGL is resolved (not through SDL)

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
  functions cannot be linked normally. `eglGetProcAddress` is the only way to reach them. The app declares its
  function table with the `PFNGL...PROC` types from `GL/glcorearb.h` (`GL_FUNCS` in `app/main.cpp`).

## 4. Startup and driver selection

```mermaid
sequenceDiagram
    participant App as app main
    participant Env as environment
    participant EGL as libEGL
    participant Gal as libgallium
    participant Ldr as libvulkan loader
    participant Drv as Vulkan driver

    App->>Env: SDL_Init, then setup_environment
    Note over Env: MESA_LOADER_DRIVER_OVERRIDE=zink<br/>VK_DRIVER_FILES=exe dir/etc/vulkan/icd.d/ICD.json<br/>MESA_GL_VERSION_OVERRIDE=3.3FC<br/>MESA_GLSL_VERSION_OVERRIDE=330<br/>variables only set if not already set
    App->>EGL: eglInitialize on the surfaceless display
    EGL->>Gal: create DRI screen for Zink
    Note over EGL,Gal: Local Mesa patch: with no DRM device, fall back to Zink on the real GPU
    Gal->>Ldr: dlopen @rpath/libvulkan.1.dylib
    Ldr->>Env: read VK_DRIVER_FILES
    Ldr->>Drv: load library_path from the ICD json<br/>../../../lib/driver.dylib
    Gal->>Drv: create instance, pick the GPU
    App->>EGL: eglCreateContext 3.3 core, eglMakeCurrent
    App->>App: eglGetProcAddress for GL entry points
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

## 5. Bundle layout (what `build/<variant>/` contains)

```text
vk-gl-test-<variant>            executable, rpath @executable_path/lib
lib/
  libSDL3.0.dylib               (+ symlinks)
  libEGL.1.dylib
  libgallium-26.3.1.dylib
  libvulkan.1.4.363.dylib       (+ symlinks)
  libMoltenVK.1.4.2.dylib       moltenvk variants only
  libvulkan_kosmickrisp.dylib   kosmickrisp variant only
etc/vulkan/icd.d/
  MoltenVK_icd.json | kosmickrisp_mesa_icd.aarch64.json
```

The build target `verify-isolated` checks that none of these link anything outside the system and the bundle.
