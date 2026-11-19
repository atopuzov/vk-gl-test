// Prints facts about the Vulkan driver selected via VK_DRIVER_FILES, one "key=value" per line.
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *kInteresting[] = {
    "VK_EXT_transform_feedback", "VK_EXT_depth_clip_enable", "VK_EXT_custom_border_color",
    "VK_EXT_robustness2", "VK_KHR_robustness2", "VK_EXT_vertex_input_dynamic_state",
    "VK_EXT_extended_dynamic_state", "VK_EXT_provoking_vertex", "VK_EXT_conditional_rendering",
    "VK_EXT_line_rasterization", "VK_EXT_primitive_topology_list_restart",
    "VK_KHR_driver_properties", "VK_KHR_portability_subset",
};

static int has(const VkExtensionProperties *e, uint32_t n, const char *name) {
  for (uint32_t i = 0; i < n; i++)
    if (!strcmp(e[i].extensionName, name)) return 1;
  return 0;
}

int main(void) {
  const char *iext[] = {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME};
  VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
  VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                             .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
                             .enabledExtensionCount = 1, .ppEnabledExtensionNames = iext};
  VkInstance inst;
  VkResult r = vkCreateInstance(&ci, NULL, &inst);
  if (r) { printf("vk.error=vkCreateInstance failed (%d)\n", r); return 1; }
  uint32_t n = 0;
  vkEnumeratePhysicalDevices(inst, &n, NULL);
  if (!n) { printf("vk.error=no physical devices\n"); return 1; }
  VkPhysicalDevice *devs = malloc(n * sizeof *devs);
  vkEnumeratePhysicalDevices(inst, &n, devs);
  VkPhysicalDevice d = devs[0];

  uint32_t ne = 0;
  vkEnumerateDeviceExtensionProperties(d, NULL, &ne, NULL);
  VkExtensionProperties *ext = malloc(ne * sizeof *ext);
  vkEnumerateDeviceExtensionProperties(d, NULL, &ne, ext);

  VkPhysicalDeviceDriverProperties drv = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
  VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  if (has(ext, ne, "VK_KHR_driver_properties")) p2.pNext = &drv;
  vkGetPhysicalDeviceProperties2(d, &p2);
  printf("vk.device=%s\n", p2.properties.deviceName);
  printf("vk.api_version=%u.%u.%u\n", VK_VERSION_MAJOR(p2.properties.apiVersion),
         VK_VERSION_MINOR(p2.properties.apiVersion), VK_VERSION_PATCH(p2.properties.apiVersion));
  if (p2.pNext) printf("vk.driver=%s %s\n", drv.driverName, drv.driverInfo);
  printf("vk.device_extension_count=%u\n", ne);
  for (unsigned i = 0; i < sizeof kInteresting / sizeof *kInteresting; i++)
    printf("vk.ext.%s=%s\n", kInteresting[i], has(ext, ne, kInteresting[i]) ? "yes" : "no");

  VkPhysicalDeviceRobustness2FeaturesEXT rb2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
  VkPhysicalDeviceTransformFeedbackFeaturesEXT tf = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT};
  VkPhysicalDeviceDepthClipEnableFeaturesEXT dc = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
  VkPhysicalDeviceCustomBorderColorFeaturesEXT cb = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
  void *chain = NULL;
  int hr2 = has(ext, ne, "VK_EXT_robustness2") || has(ext, ne, "VK_KHR_robustness2");
  int htf = has(ext, ne, "VK_EXT_transform_feedback");
  int hdc = has(ext, ne, "VK_EXT_depth_clip_enable");
  int hcb = has(ext, ne, "VK_EXT_custom_border_color");
  if (hr2) { rb2.pNext = chain; chain = &rb2; }
  if (htf) { tf.pNext = chain; chain = &tf; }
  if (hdc) { dc.pNext = chain; chain = &dc; }
  if (hcb) { cb.pNext = chain; chain = &cb; }
  VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = chain};
  vkGetPhysicalDeviceFeatures2(d, &f2);
  printf("vk.feature.geometryShader=%u\n", f2.features.geometryShader);
  printf("vk.feature.tessellationShader=%u\n", f2.features.tessellationShader);
  printf("vk.feature.logicOp=%u\n", f2.features.logicOp);
  printf("vk.feature.robustness2.nullDescriptor=%s\n", hr2 ? (rb2.nullDescriptor ? "1" : "0") : "n/a (extension missing)");
  printf("vk.feature.transformFeedback=%s\n", htf ? (tf.transformFeedback ? "1" : "0") : "n/a (extension missing)");
  printf("vk.feature.depthClipEnable=%s\n", hdc ? (dc.depthClipEnable ? "1" : "0") : "n/a (extension missing)");
  printf("vk.feature.customBorderColors=%s\n", hcb ? (cb.customBorderColors ? "1" : "0") : "n/a (extension missing)");
  return 0;
}
