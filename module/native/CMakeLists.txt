cmake_minimum_required(VERSION 3.18)
project(root_game_turbo LANGUAGES C CXX)

# Keep the produced .so name aligned with build.py and the installer template.
if(NOT MODULE_NAME)
    set(MODULE_NAME "zygisk-next-module-test")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Vendor Dobby so builds do not depend on network access. Link only its static
# target; its separate shared library must not be packaged as a Zygisk module.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
set(Plugin.SymbolResolver OFF CACHE BOOL "" FORCE)
set(NearBranch ON CACHE BOOL "" FORCE)
set(DOBBY_GENERATE_SHARED OFF CACHE BOOL "" FORCE)
set(BUILD_TEST OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/dobby EXCLUDE_FROM_ALL)
target_compile_definitions(dobby PRIVATE DOBBY_REQUIRE_SHORT_ARM64_PATCH=1)

option(RTX_GPU_NAME_ONLY "Exclude legacy LOD, resolution, shader and geometry hooks" ON)
option(RTX_FRAME_GENERATION "Enable configurable experimental Vulkan/GLES frame interpolation" ON)

if(RTX_FRAME_GENERATION AND NOT RTX_GPU_NAME_ONLY)
    message(FATAL_ERROR "Frame generation requires RTX_GPU_NAME_ONLY=ON to keep other render modifications disabled")
endif()

set(LSPLANT_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LSPLANT_STANDALONE OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/lsplant/lsplant/src/main/jni EXCLUDE_FROM_ALL)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(SURFACE_SDK_ROOT "${ANDROID_NDK}/../.." ABSOLUTE)
set(SCREEN_DEX_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/screen_hooks_dex.h")
set(SCREEN_JAVA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/rootgameturbo/screen")
set(SCREEN_JAVA
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shared/java/com/yassernull/rootgameturbo/screen/WindowRaster.java"
    "${SCREEN_JAVA_DIR}/ScreenHooks.java"
    "${SCREEN_JAVA_DIR}/ScreenProfile.java"
    "${SCREEN_JAVA_DIR}/ScreenMetrics.java"
    "${SCREEN_JAVA_DIR}/ScreenModes.java"
    "${SCREEN_JAVA_DIR}/SurfaceResolution.java"
    "${SCREEN_JAVA_DIR}/SurfaceFrameRate.java"
    "${SCREEN_JAVA_DIR}/WindowFrameRate.java"
    "${SCREEN_JAVA_DIR}/UiFrameLimiter.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/rootgameturbo/overrides/OverrideHooks.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/rootgameturbo/overrides/PropertyOverrides.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/rootgameturbo/overrides/SettingsOverrides.java"
)
add_custom_command(OUTPUT "${SCREEN_DEX_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
            --sdk "${SURFACE_SDK_ROOT}" --source ${SCREEN_JAVA} --output "${SCREEN_DEX_HEADER}" --symbol kScreenHookDex
    DEPENDS ${SCREEN_JAVA} "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
    VERBATIM
)

if(NOT RTX_GPU_NAME_ONLY)
set(SURFACE_DEX_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/surface_hook_dex.h")
set(SURFACE_JAVA "${CMAKE_CURRENT_SOURCE_DIR}/../java/io/github/rtxzygisk/SurfaceResolutionHook.java")
add_custom_command(OUTPUT "${SURFACE_DEX_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
            --sdk "${SURFACE_SDK_ROOT}" --source "${SURFACE_JAVA}" --output "${SURFACE_DEX_HEADER}"
    DEPENDS "${SURFACE_JAVA}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
    VERBATIM
)
endif()

add_library(${MODULE_NAME} SHARED
    src/main.cpp
    src/hooks.cpp
    src/gpu_name.cpp
    src/gpu_versions.cpp
    src/cpu_file.cpp
    src/lsfg/config.cpp
    src/overrides/config.cpp
    src/overrides/properties.cpp
    src/overrides/java_hooks.cpp
    src/settings.cpp
    src/profile_config.cpp
    src/fps_limiter.cpp
    src/screen/config.cpp
    src/screen/java_hooks.cpp
    src/screen/native_surface.cpp
    src/screen/render_window.cpp
    src/screen/egl_resolution.cpp
    src/screen/vulkan_resolution.cpp
    "${SCREEN_DEX_HEADER}"
)
target_include_directories(${MODULE_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(${MODULE_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../shared/native")
target_link_libraries(${MODULE_NAME} lsplant_static)

if(RTX_FRAME_GENERATION)
    add_subdirectory(third_party/dxbc EXCLUDE_FROM_ALL)
    set(LSFG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lsfg/framegen")
    file(GLOB LSFG_STAGES "${LSFG_DIR}/v3.1_src/shaders/*.cpp" "${LSFG_DIR}/v3.1p_src/shaders/*.cpp")
    add_library(rgt_lsfg STATIC
        src/lsfg/core_resources.cpp src/lsfg/runtime.cpp
        "${LSFG_DIR}/src/common/exception.cpp"
        "${LSFG_DIR}/src/core/descriptorset.cpp" "${LSFG_DIR}/src/core/descriptorpool.cpp"
        "${LSFG_DIR}/src/core/pipeline.cpp" "${LSFG_DIR}/src/core/sampler.cpp" "${LSFG_DIR}/src/core/shadermodule.cpp"
        "${LSFG_DIR}/src/pool/resourcepool.cpp" "${LSFG_DIR}/src/pool/shaderpool.cpp" ${LSFG_STAGES})
    set_target_properties(rgt_lsfg PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_include_directories(rgt_lsfg PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/lsfg"
        "${LSFG_DIR}/include" "${LSFG_DIR}/v3.1_include" "${LSFG_DIR}/v3.1p_include")
    target_link_libraries(${MODULE_NAME} rgt_lsfg dxbc)
    target_sources(${MODULE_NAME} PRIVATE src/lsfg/shaders.cpp src/lsfg/files.cpp src/lsfg/device.cpp
        src/lsfg/gles/api.cpp src/lsfg/gles/errors.cpp src/lsfg/gles/device.cpp src/lsfg/gles/commands.cpp
        src/lsfg/gles/resources.cpp src/lsfg/gles/presentation.cpp)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(GLSLANG_COMPILER NAMES glslangValidator glslang REQUIRED)
    set(NULL_FG_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/null_fg_shaders.h")
    add_custom_command(OUTPUT "${NULL_FG_HEADER}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_null_fg_shaders.py"
                --compiler "${GLSLANG_COMPILER}" --source "${CMAKE_CURRENT_SOURCE_DIR}/shaders/null_fg_common.glsl" --output "${NULL_FG_HEADER}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/null_fg_common.glsl" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_null_fg_shaders.py"
        VERBATIM)
    target_sources(${MODULE_NAME} PRIVATE src/null_fg/vulkan.cpp src/null_fg/gles.cpp
        src/presentation/common.cpp src/presentation/gles.cpp src/presentation/vulkan.cpp
        src/overlay/counter.cpp src/overlay/gles.cpp src/overlay/vulkan.cpp "${NULL_FG_HEADER}")
    set(MOTION_BLUR_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/motion_blur_shaders.h")
    add_custom_command(OUTPUT "${MOTION_BLUR_HEADER}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_motion_blur_shaders.py"
                --compiler "${GLSLANG_COMPILER}" --source "${CMAKE_CURRENT_SOURCE_DIR}/shaders/motion_blur_common.glsl" --output "${MOTION_BLUR_HEADER}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/motion_blur_common.glsl" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_motion_blur_shaders.py"
        VERBATIM)
    target_sources(${MODULE_NAME} PRIVATE src/motion_blur/gles.cpp src/motion_blur/vulkan.cpp
        src/motion_blur/vulkan_resources.cpp "${MOTION_BLUR_HEADER}")
    set(FRAMEGEN_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/framegen_shaders.h")
    add_custom_command(OUTPUT "${FRAMEGEN_HEADER}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_framegen_shaders.py"
                --compiler "${GLSLANG_COMPILER}" --source "${CMAKE_CURRENT_SOURCE_DIR}/shaders" --output "${FRAMEGEN_HEADER}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/framegen_motion.comp"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/framegen_interpolate.comp"
                "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_framegen_shaders.py"
        VERBATIM
    )
    target_sources(${MODULE_NAME} PRIVATE
        src/framegen/hooks.cpp
        src/framegen/resources.cpp
        src/framegen/commands.cpp
        src/framegen/surface.cpp
        src/framegen/telemetry.cpp
        src/framegen/timing.cpp
        src/framegen/adaptive.cpp
        src/framegen/target.cpp
        "${FRAMEGEN_HEADER}"
    )
    target_include_directories(${MODULE_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(${MODULE_NAME} PRIVATE RTX_FRAME_GENERATION=1)
endif()

if(RTX_GPU_NAME_ONLY)
    target_compile_definitions(${MODULE_NAME} PRIVATE RTX_GPU_NAME_ONLY=1)
else()
target_sources(${MODULE_NAME} PRIVATE
    src/lod.cpp
    src/shaders.cpp
    src/geometry.cpp
    src/frame_pacing.cpp
    src/resolution.cpp
    src/surface_view_hook.cpp
    "${SURFACE_DEX_HEADER}"
)
target_include_directories(${MODULE_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(${MODULE_NAME} lsplant_static)
endif()

target_include_directories(${MODULE_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

find_library(LOG_LIB log)
find_library(DL_LIB dl)

target_link_libraries(${MODULE_NAME}
    dobby
    ${LOG_LIB}
    ${DL_LIB}
)

if(NOT RTX_GPU_NAME_ONLY)
    find_library(ANDROID_LIB android)
    target_link_libraries(${MODULE_NAME} ${ANDROID_LIB})
endif()

# REGISTER_ZYGISK_MODULE exports the ordinary Zygisk entry point.
set_target_properties(${MODULE_NAME} PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    LINK_FLAGS "-Wl,--exclude-libs,ALL"
)

if(DEBUG_SYMBOLS_PATH)
    add_custom_command(TARGET ${MODULE_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DEBUG_SYMBOLS_PATH}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${MODULE_NAME}>"
                "${DEBUG_SYMBOLS_PATH}/$<TARGET_FILE_NAME:${MODULE_NAME}>"
        COMMAND ${CMAKE_STRIP} --strip-unneeded "$<TARGET_FILE:${MODULE_NAME}>"
        VERBATIM
    )
endif()
