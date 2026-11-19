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

## Known limitations of the resulting stack (observed with the spike, Mesa 26.3.1 + MoltenVK 1.4.2)

- Zink over MoltenVK natively exposes only GL 2.1 here (3.0+ context creation fails with
  `EGL_BAD_MATCH`). The cause is not verified. Running with `MESA_GL_VERSION_OVERRIDE=3.3FC
  MESA_GLSL_VERSION_OVERRIDE=330` gives a working 3.3 core context for basic rendering.
- Zink warns that MoltenVK lacks `logicOp` and `VK_EXT_custom_border_color`.

Note for Mesa: its `CLAUDE.md` asks AI agents not to contribute to Mesa upstream or write prose for
it. These patches are local build fixes only; if you submit one upstream, write the text yourself
and add the `Assisted-by: LLM` trailer.
