// Selects Mesa's Zink and the Vulkan driver through environment variables. Must run before
// glctx::Context::create(): Mesa and the Vulkan loader read these variables at initialisation.
// Variables the user already set are never overwritten.
#pragma once

#include <string>

namespace glctx {

struct EnvConfig {
  // Directory of the executable with a trailing slash (e.g. SDL_GetBasePath()); the Vulkan ICD manifest
  // is looked up at <base_dir>etc/vulkan/icd.d/<icd_manifest>. Leave empty to not set VK_DRIVER_FILES.
  std::string base_dir;
  std::string icd_manifest;  // e.g. "MoltenVK_icd.json"
  // Optional MESA_GL_VERSION_OVERRIDE / MESA_GLSL_VERSION_OVERRIDE (e.g. "3.3FC" / "330"). The override
  // only changes what Mesa reports; it does not add missing features (see docs/OBSERVATIONS.md).
  std::string gl_version_override;
  std::string glsl_version_override;
  bool quiet_vulkan_driver = false;  // MVK_CONFIG_LOG_LEVEL=1 (errors only), MoltenVK only
};

void configure_environment(const EnvConfig &config);

}  // namespace glctx
