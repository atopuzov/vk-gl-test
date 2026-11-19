#include "glctx/runtime_env.h"

#include <cstdlib>

namespace glctx {

void configure_environment(const EnvConfig &config) {
  setenv("MESA_LOADER_DRIVER_OVERRIDE", "zink", 0);
  if (!config.base_dir.empty() && !config.icd_manifest.empty()) {
    const std::string icd = config.base_dir + "etc/vulkan/icd.d/" + config.icd_manifest;
    setenv("VK_DRIVER_FILES", icd.c_str(), 0);
  }
  if (!config.gl_version_override.empty())
    setenv("MESA_GL_VERSION_OVERRIDE", config.gl_version_override.c_str(), 0);
  if (!config.glsl_version_override.empty())
    setenv("MESA_GLSL_VERSION_OVERRIDE", config.glsl_version_override.c_str(), 0);
  if (config.quiet_vulkan_driver) setenv("MVK_CONFIG_LOG_LEVEL", "1", 0);
}

}  // namespace glctx
