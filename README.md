# vk-gl-test

SDL3 + modern OpenGL on macOS, with GL provided by Mesa Zink over:

- **MoltenVK** (arm64 and x86_64)
- **KosmicKrisp** (Mesa's Vulkan-on-Metal driver; arm64 only, needs macOS 26+)

All dependencies are built locally from pinned sources (`deps/versions.env`),
isolated from Homebrew/MacPorts, and committed prebuilt under `deps/prebuilt/`
via Git LFS. Run `git lfs pull` after cloning.

Status: scaffolding. See git log for progress.
