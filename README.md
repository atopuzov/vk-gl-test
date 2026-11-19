# vk-gl-test

SDL3 + modern OpenGL on macOS, with GL provided by Mesa Zink over:

- **MoltenVK** (arm64 and x86_64)
- **KosmicKrisp** (Mesa's Vulkan-on-Metal driver; arm64 only, needs macOS 26+)

All dependencies are built locally from pinned sources (`deps/versions.env`),
isolated from Homebrew/MacPorts, and committed prebuilt under `deps/prebuilt/`
via Git LFS. Run `git lfs pull` after cloning.

Status: scaffolding. See git log for progress.

## Isolation

- `deps/scripts/env.sh` — source it to get a sanitized build env (no Homebrew/MacPorts on
  `PATH`, no `PKG_CONFIG_PATH`/`CPATH`/`DYLD_*`). Host *tools* (cmake, ninja, meson, git, python3)
  are symlinked into `deps/work/tools-bin`; libraries must come only from our own builds.
- `deps/scripts/verify_isolated.sh <path>...` — fails if any Mach-O references
  `/opt/homebrew`, `/usr/local`, `/opt/local` or `/Users/...` (install names or rpaths).
