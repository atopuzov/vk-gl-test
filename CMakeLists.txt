cmake_minimum_required(VERSION 3.25)
project(vk_gl_test LANGUAGES C CXX)

# Variant: which Vulkan driver Zink runs on.
set(APP_VULKAN_DRIVER "moltenvk" CACHE STRING "Vulkan driver under Zink: moltenvk | kosmickrisp")
set_property(CACHE APP_VULKAN_DRIVER PROPERTY STRINGS moltenvk kosmickrisp)

# Exactly one architecture; dependencies come from deps/prebuilt/<arch> only.
if(NOT CMAKE_OSX_ARCHITECTURES MATCHES "^(arm64|x86_64)$")
  message(FATAL_ERROR "Set CMAKE_OSX_ARCHITECTURES to exactly one of arm64 or x86_64 (use a preset).")
endif()
set(APP_ARCH "${CMAKE_OSX_ARCHITECTURES}")
if(APP_VULKAN_DRIVER STREQUAL "kosmickrisp" AND NOT APP_ARCH STREQUAL "arm64")
  message(FATAL_ERROR "KosmicKrisp is Apple Silicon (arm64) only.")
endif()

set(DEPS_PREFIX "${CMAKE_SOURCE_DIR}/deps/prebuilt/${APP_ARCH}")
if(NOT EXISTS "${DEPS_PREFIX}/lib")
  message(FATAL_ERROR "Missing ${DEPS_PREFIX}/lib - run `git lfs pull`.")
endif()

# Never pick up system/Homebrew/MacPorts packages.
set(CMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH OFF)
set(CMAKE_FIND_USE_CMAKE_SYSTEM_PATH OFF)
set(CMAKE_FIND_USE_PACKAGE_REGISTRY OFF)
set(CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY OFF)

find_package(SDL3 CONFIG REQUIRED PATHS "${DEPS_PREFIX}" NO_DEFAULT_PATH)
find_library(MESA_EGL NAMES EGL PATHS "${DEPS_PREFIX}/lib" NO_DEFAULT_PATH REQUIRED)

# --- per-variant driver files ---
if(APP_VULKAN_DRIVER STREQUAL "moltenvk")
  set(DRIVER_LIB_GLOBS "libMoltenVK*.dylib")
  set(ICD_GLOB "MoltenVK_icd.json")
  set(APP_QUIET_VULKAN_DRIVER ON)
elseif(APP_VULKAN_DRIVER STREQUAL "kosmickrisp")
  set(DRIVER_LIB_GLOBS "libvulkan_kosmickrisp*.dylib")
  set(ICD_GLOB "*kosmickrisp*.json")
else()
  message(FATAL_ERROR "APP_VULKAN_DRIVER must be moltenvk or kosmickrisp")
endif()
file(GLOB ICD_FILES "${DEPS_PREFIX}/etc/vulkan/icd.d/${ICD_GLOB}")
list(LENGTH ICD_FILES ICD_COUNT)
if(NOT ICD_COUNT EQUAL 1)
  message(FATAL_ERROR "Expected exactly one ICD json matching ${ICD_GLOB} in ${DEPS_PREFIX}/etc/vulkan/icd.d (found ${ICD_COUNT})")
endif()
list(GET ICD_FILES 0 ICD_FILE)
get_filename_component(ICD_NAME "${ICD_FILE}" NAME)

# Zink on both Metal-backed drivers natively exposes only GL 2.1 (observed; see README), so request 3.3 core.
set(APP_GL_VERSION_OVERRIDE "3.3FC")

# OpenGL context creation + GL function loading (no SDL dependency); see docs/ARCHITECTURE.md.
add_library(glctx STATIC app/glctx/gl_context.cpp app/glctx/runtime_env.cpp third_party/glad/src/gl.c)
set_target_properties(glctx PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_include_directories(glctx PUBLIC third_party/glad/include app)
target_include_directories(glctx SYSTEM PRIVATE "${DEPS_PREFIX}/include")   # EGL headers from Mesa
target_link_libraries(glctx PUBLIC "${MESA_EGL}")

add_executable(app app/main.cpp)
set_target_properties(app PROPERTIES
  OUTPUT_NAME "vk-gl-test-${APP_VULKAN_DRIVER}"
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
  BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "@executable_path/lib")
target_link_libraries(app PRIVATE glctx SDL3::SDL3)
target_compile_definitions(app PRIVATE
  APP_VK_ICD_JSON="${ICD_NAME}" APP_VARIANT="${APP_VULKAN_DRIVER}-${APP_ARCH}")
if(APP_GL_VERSION_OVERRIDE)
  target_compile_definitions(app PRIVATE APP_GL_VERSION_OVERRIDE="${APP_GL_VERSION_OVERRIDE}")
endif()
if(APP_QUIET_VULKAN_DRIVER)
  target_compile_definitions(app PRIVATE APP_QUIET_VULKAN_DRIVER)
endif()
target_compile_options(app PRIVATE -Wall -Wextra)

# --- assemble a self-contained runtime next to the executable (symlinks preserved) ---
set(RT_DIR "$<TARGET_FILE_DIR:app>")
set(LIB_GLOBS libSDL3*.dylib libEGL*.dylib libgallium*.dylib libvulkan.*dylib ${DRIVER_LIB_GLOBS})
list(JOIN LIB_GLOBS " " LIB_GLOBS_STR)
add_custom_command(TARGET app POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${RT_DIR}/lib" "${RT_DIR}/etc/vulkan/icd.d"
  COMMAND ${CMAKE_COMMAND} -E env "DEPS_LIB=${DEPS_PREFIX}/lib" "RT_LIB=${RT_DIR}/lib"
          /bin/sh -c "cd \"$DEPS_LIB\" && for g in ${LIB_GLOBS_STR}; do for f in $g; do [ -e \"$f\" ] || [ -L \"$f\" ] || continue; rm -f \"$RT_LIB/$f\"; cp -RP \"$f\" \"$RT_LIB/\"; done; done"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ICD_FILE}" "${RT_DIR}/etc/vulkan/icd.d/${ICD_NAME}"
  VERBATIM COMMENT "Assembling runtime (${APP_VULKAN_DRIVER}/${APP_ARCH})")

add_custom_target(verify-isolated
  COMMAND /bin/bash "${CMAKE_SOURCE_DIR}/deps/scripts/verify_isolated.sh" "${RT_DIR}"
  DEPENDS app COMMENT "Checking the runtime links nothing outside the system and the bundle" VERBATIM)
