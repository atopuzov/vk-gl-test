# vk-gl-test

An SDL3 app that renders a rotating, lit cube with **modern OpenGL (3.3 core)** on macOS. Where OpenGL comes
from depends on the variant. Three are Mesa **Zink** (GL-on-Vulkan) on a Metal-backed Vulkan driver, and one
is Apple's own OpenGL for comparison:

| Variant | OpenGL provided by | Architectures |
|---|---|---|
| `moltenvk-arm64` / `moltenvk-x86_64` | Zink on MoltenVK | arm64, x86_64 (cross-compiled; runs on Intel or under Rosetta) |
| `kosmickrisp-arm64` | Zink on KosmicKrisp ("Cosmic Crisp", in Mesa) | arm64 only: needs Apple Silicon and macOS 26+ (Metal 4) |
| `native-arm64` / `native-x86_64` | Apple's native OpenGL (4.1 core) through SDL's GL API | arm64, x86_64. No Mesa, no Vulkan: the bundle is just SDL |

All dependencies are built from pinned sources (`deps/versions.env`), are isolated from Homebrew and
MacPorts, and are committed prebuilt under `deps/prebuilt/<arch>/` using **Git LFS**, so you don't have to
rebuild them.

## Requirements

- **Running:** macOS 13 (Ventura) or later for the MoltenVK and native variants; macOS 26+ and Apple
  Silicon for the KosmicKrisp variant. Ventura is only verified by the binaries' recorded minimum version, not by a run on
  Ventura (see `docs/OBSERVATIONS.md`).
- **Building the app:** CMake, Ninja and Xcode (everything else is in `deps/prebuilt`).

## Use

```sh
git lfs install && git clone <repo> && cd vk-gl-test    # LFS fetches deps/prebuilt
cmake --preset moltenvk-arm64          # or moltenvk-x86_64, kosmickrisp-arm64, native-arm64, native-x86_64
cmake --build --preset moltenvk-arm64
build/moltenvk-arm64/vk-gl-test-moltenvk                # Esc quits (native: build/native-arm64/vk-gl-test-native)
```

Options: `--lifecycle` (scripted resize/minimise/fullscreen self-test on a visible window; `tests/run_lifecycle.sh`), `--frames N` (exit after N frames, with a deterministic animation and a non-high-DPI 960x600 window,
so screenshots are the same on any display), `--screenshot out.bmp` (with `--frames`), `--hidden`, `--no-cull`. Build target `verify-isolated` checks the assembled runtime.
Only CMake, Ninja and Xcode are needed to build the app.

The build assembles a self-contained runtime next to the executable (`lib/` and, for Zink, `etc/vulkan/icd.d/`).
The Zink variants select Zink (`MESA_LOADER_DRIVER_OVERRIDE`) and the Vulkan driver (`VK_DRIVER_FILES`) themselves,
relative to the executable, unless you set those variables. The native variant needs none of that.

## How it works (and why it looks like this)

Full pipeline, library roles and diagrams: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md). GL context creation and
function loading live in `app/glctx/` (EGL + [GLAD](third_party/README.md)), not in SDL. In short:

- **Zink variants:** Mesa has no Cocoa window-system path for GL, and SDL's Cocoa backend creates contexts
  through Apple's own OpenGL. So the app creates a **surfaceless Mesa EGL** context (desktop GL 3.3 core),
  renders into an FBO, reads the pixels back, and presents them through an SDL texture. There is no `libGL`;
  GL entry points come from `eglGetProcAddress`.
- **Native variant:** the conventional SDL path. SDL creates the window and an Apple OpenGL context
  (`SDL_GL_*` attributes), GL functions are loaded through GLAD with `SDL_GL_GetProcAddress`, and the app
  renders straight into the window and swaps. At the same frame, its output is pixel-identical to the Zink
  variants' output.

## Known limitations

- **The MoltenVK variant needs local patches** (MoltenVK `nullDescriptor`, plus a Mesa EGL patch used by
  every variant); see `deps/patches/README.md`. Treat Zink over MoltenVK as experimental. Zink warns that
  MoltenVK lacks `logicOp`, `VK_EXT_custom_border_color` and `VK_EXT_depth_clip_enable`.
- **Both drivers natively expose only GL 2.1** through Zink here (3.0+ context creation fails), so the app
  sets `MESA_GL_VERSION_OVERRIDE=3.3FC` to get a 3.3 core context. Likely cause (consistent with the
  sources, not verified by experiment): neither driver supports `VK_EXT_transform_feedback`, which Zink
  needs for GL 3.0. The override does not add features. Measured under it: transform feedback fails on both
  drivers; geometry shaders fail on both (MoltenVK: compile error; KosmicKrisp: compiles but silently draws
  nothing); tessellation and GLSL 3.30/4.10 draws work. See `docs/OBSERVATIONS.md`.
- KosmicKrisp only warns about `VK_EXT_custom_border_color`. Mesa's docs say `MESA_KK_EXPERIMENTAL=custom_border`
  advertises it; in an earlier ad-hoc run with `MESA_KK_EXPERIMENTAL=all` the warning disappeared and native
  GL stayed 2.1 (not part of `tests/`, so not re-checked since).
- **Not a conformant GL 3.3 implementation.** The Zink stacks work for applications that avoid transform
  feedback, geometry shaders and a few other features (MoltenVK: 64 of 75 sweep tests pass, KosmicKrisp: 69,
  Apple native: 72 of the 72 it runs). Details and verdict: "Suitability for OpenGL 3.3 applications" in
  `docs/OBSERVATIONS.md`.
- Every frame is read back from the GPU and presented through an SDL texture. Measured on an M4 Pro: the
  read-back is cheap (0.2 to 0.4 ms up to 1920x1200); a full Zink frame takes about 8.3 ms, nearly all of it
  SDL's present (see `docs/OBSERVATIONS.md`, Performance).
- KosmicKrisp is arm64/macOS 26+ only; there is no x86_64 KosmicKrisp.
- x86_64 builds were tested under Rosetta on an Apple Silicon Mac only, not on an Intel Mac.

## Test results

What was measured about GL support on these drivers (transform feedback, geometry/tessellation shaders,
version caps), and what was only inferred: `docs/OBSERVATIONS.md`. Re-run with `tests/run_probes.sh`. Timings (frame stages, draw calls, fill rate, compile time):
`tests/gl_bench.cpp`, run by `tests/run_bench.sh`, results in `docs/OBSERVATIONS.md` (Performance).

`tests/` holds the probe programs: `vk_probe.c` (Vulkan extensions and features per driver), `gl_probe.c`
(GL context ladder and info for the Zink stacks) and `gl_sweep.cpp` (75 pixel-checked GL 3.3 core feature tests
built on `glctx`, run on the Zink stacks and, with `--native`, on Apple's own OpenGL; tests skip when a format or
extension is unavailable), each test in its own process. `run_probes.sh` builds them against
`deps/prebuilt/<arch>`, runs every variant (the Zink ones natively and with the version override), and
regenerates `docs/observations-raw.md`. Result on this machine: Apple's native OpenGL passes everything it
runs; the Zink stacks have gaps (transform feedback, geometry shaders and others; see `docs/OBSERVATIONS.md`).

## Isolation

- `deps/scripts/env.sh` gives a sanitized build environment (no Homebrew/MacPorts on `PATH`, no
  `PKG_CONFIG_PATH`/`CPATH`/`DYLD_*`). Host *tools* (cmake, ninja, meson, git, python3) are symlinked in
  from wherever they are installed; no *libraries* come from the system package managers.
- Tools that are too old on macOS are built locally into `deps/work/` (bison 3; for KosmicKrisp, LLVM+clang,
  SPIRV-LLVM-Translator, SPIRV-Tools). They are build-time only and never linked into the prebuilts.
- `deps/scripts/verify_isolated.sh <path>...` fails if any Mach-O references `/opt/homebrew`, `/usr/local`,
  `/opt/local` or `/Users/...` (install names or rpaths). All build scripts run it on their output.

## Rebuilding the dependencies

Run from the repo root, in this order (each script is idempotent and verifies the pinned commits):

```sh
deps/scripts/build_sdl.sh arm64 && deps/scripts/build_sdl.sh x86_64
deps/scripts/build_vulkan_loader.sh arm64 && deps/scripts/build_vulkan_loader.sh x86_64
deps/scripts/build_moltenvk.sh arm64 && deps/scripts/build_moltenvk.sh x86_64
python3 -m venv deps/venv && deps/venv/bin/pip install mako pyyaml packaging setuptools   # once
deps/scripts/build_mesa.sh x86_64          # Zink + EGL, cross-compiled (deps/cross/macos-x86_64.ini)
KOSMICKRISP=1 deps/scripts/build_mesa.sh arm64   # Zink + EGL + KosmicKrisp; first builds the host LLVM toolchain (long)
```

`deps/scripts/gen_glad.sh` regenerates the committed GLAD loader in `third_party/glad` (only needed to change the GL
version or extensions). Versions and commits: `deps/versions.env`. Local patches (applied automatically): `deps/patches/`.
Sources and intermediates go to `deps/work/` (git-ignored). Spike used while bringing this up:
`spike/egl_gl_test.c` (EGL + Zink context, FBO clear, pixel readback).
