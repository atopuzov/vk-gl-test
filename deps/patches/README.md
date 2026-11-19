# Local patches

Upstream sources are pinned in `../versions.env`. Patches here are applied automatically,
in filename order, by the `build_*.sh` scripts (via `apply_patches` in `../scripts/common.sh`)
to a fresh checkout of the pinned commit. Directory name = source checkout name under
`deps/work/src/`. Patches are plain `git diff` output, applied with `git apply`.

To add a patch: edit the checkout under `deps/work/src/<name>`, then
`git -C deps/work/src/<name> diff > deps/patches/<name>/NNNN-short-name.patch`.

## mesa

| Patch | Why |
|---|---|
| `0001-egl-surfaceless-fall-back-to-zink-without-drm.patch` | macOS has no DRM nodes. Mesa's surfaceless EGL only falls back to its no-DRM path when `LIBGL_ALWAYS_SOFTWARE` is set, which makes Zink demand a CPU Vulkan device. The patch also takes that fallback when Zink is requested (`MESA_LOADER_DRIVER_OVERRIDE=zink`), so Zink can use the real GPU. Verified with Mesa 26.3.1: without it `eglInitialize` fails with "failed to create dri2 screen". |

## MoltenVK

| Patch | Why |
|---|---|
| `0001-report-robustness2-nullDescriptor.patch` | Zink (Mesa 26.3.1 and current Mesa `main`) refuses to start unless the device reports `robustness2.nullDescriptor`; MoltenVK 1.4.2 (and current `main`) hardcodes it to `false`. The patch reports `true`. Experimental: verified only that Zink starts and a basic GL render is correct on Apple M4 Pro; MoltenVK's behaviour for `VK_NULL_HANDLE` descriptors in other situations is untested. |

## Known limitations of the resulting stack (Mesa 26.3.1, MoltenVK 1.4.2, KosmicKrisp from the same Mesa)

Measured on one machine (Apple M4 Pro, macOS 27.0.1); details and the raw output are in
[`../../docs/OBSERVATIONS.md`](../../docs/OBSERVATIONS.md) and `../../docs/observations-raw.md`.

- Through Zink, **both** MoltenVK and KosmicKrisp natively expose only GL 2.1 (3.0+ context creation fails
  with `EGL_BAD_MATCH`). Neither driver reports `VK_EXT_transform_feedback`, which Mesa requires for GL 3.0
  (read from the source; the cause was not isolated by experiment). `MESA_GL_VERSION_OVERRIDE=4.1FC
  MESA_GLSL_VERSION_OVERRIDE=410` creates a 4.1 core context on both, but does not add the features:
  - Transform feedback does not work (captures zeros, `GL_INVALID_ENUM`).
  - Geometry shaders do not work: a compile error on MoltenVK; on KosmicKrisp they compile and silently
    draw nothing.
  - GLSL 3.30/4.10 draws, tessellation, and most of a 70-test GL 3.3 sweep work. Gaps found there:
    MoltenVK has no working `GL_DEPTH_CLAMP`, no logic ops, returns the wrong provoking vertex for flat
    varyings (GL's default is the last vertex) and reports 0 ns for timer queries, and `glReadPixels` of depth returns 0 (depth content itself is correct); KosmicKrisp has no
    wireframe polygon mode; **neither** supports custom `GL_CLAMP_TO_BORDER` colours by default (KosmicKrisp
    does with `MESA_KK_EXPERIMENTAL=custom_border`) or toggling `GL_TEXTURE_CUBE_MAP_SEAMLESS` between draws.
- Zink warns that MoltenVK lacks `logicOp`, `VK_EXT_custom_border_color` and (at draw time)
  `VK_EXT_depth_clip_enable`; on KosmicKrisp only `VK_EXT_custom_border_color`.
- Re-run `tests/run_probes.sh` after changing any dependency version or patch to refresh these results.

Note for Mesa: its `CLAUDE.md` asks AI agents not to contribute to Mesa upstream or write prose for
it. These patches are local build fixes only; if you submit one upstream, write the text yourself
and add the `Assisted-by: LLM` trailer.
