cmake_minimum_required(VERSION 3.18)
project(robian_game_turbo LANGUAGES C CXX)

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
# Dobby and LSPlant are at the top of the tree, outside this source dir, so
# each needs a binary dir of its own.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../dobby" "${CMAKE_CURRENT_BINARY_DIR}/dobby" EXCLUDE_FROM_ALL)
target_compile_definitions(dobby PRIVATE DOBBY_REQUIRE_SHORT_ARM64_PATCH=1)

set(LSPLANT_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(LSPLANT_STANDALONE OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../lsplant/lsplant/src/main/jni" "${CMAKE_CURRENT_BINARY_DIR}/lsplant" EXCLUDE_FROM_ALL)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(SURFACE_SDK_ROOT "${ANDROID_NDK}/../.." ABSOLUTE)
set(SCREEN_DEX_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/screen_hooks_dex.h")
set(SCREEN_JAVA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/robiangameturbo/screen")
set(SCREEN_JAVA
    "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/java/com/yassernull/robiangameturbo/screen/WindowRaster.java"
    "${SCREEN_JAVA_DIR}/ScreenHooks.java"
    "${SCREEN_JAVA_DIR}/ScreenProfile.java"
    "${SCREEN_JAVA_DIR}/ScreenMetrics.java"
    "${SCREEN_JAVA_DIR}/ScreenModes.java"
    "${SCREEN_JAVA_DIR}/SurfaceResolution.java"
    "${SCREEN_JAVA_DIR}/SurfaceFrameRate.java"
    "${SCREEN_JAVA_DIR}/WindowFrameRate.java"
    "${SCREEN_JAVA_DIR}/UiFrameLimiter.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/robiangameturbo/overrides/OverrideHooks.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/robiangameturbo/overrides/PropertyOverrides.java"
    "${CMAKE_CURRENT_SOURCE_DIR}/../java/com/yassernull/robiangameturbo/overrides/SettingsOverrides.java"
)
add_custom_command(OUTPUT "${SCREEN_DEX_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
            --sdk "${SURFACE_SDK_ROOT}" --source ${SCREEN_JAVA} --output "${SCREEN_DEX_HEADER}" --symbol kScreenHookDex
    DEPENDS ${SCREEN_JAVA} "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build_surface_hook.py"
    VERBATIM
)

# The shared graphics engine: one source list for this module and for the
# virtual environment (Bcore's Android.mk reads the same file).
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
file(STRINGS "${REPO_ROOT}/engine/SOURCES.txt" ENGINE_LIST)
set(ENGINE_SOURCES "")
foreach(source IN LISTS ENGINE_LIST)
    list(APPEND ENGINE_SOURCES "${REPO_ROOT}/engine/${source}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${REPO_ROOT}/engine/SOURCES.txt")

add_library(${MODULE_NAME} SHARED
    src/main.cpp
    src/hooks.cpp
    src/cpu_file.cpp
    src/overrides/config.cpp
    src/overrides/properties.cpp
    src/overrides/java_hooks.cpp
    src/settings.cpp
    src/profile_config.cpp
    src/fps_limiter.cpp
    src/engine_host.cpp
    src/screen/config.cpp
    src/screen/java_hooks.cpp
    ${ENGINE_SOURCES}
    "${SCREEN_DEX_HEADER}"
)
# Build target flag, chosen by the build (build.py passes -DENGINE_TARGET=MAGISK).
# The virtual environment builds the same engine with ENGINE_TARGET_VIRTUAL through
# Bcore's Android.mk; this CMake project only produces the Zygisk module.
if(NOT ENGINE_TARGET)
    set(ENGINE_TARGET MAGISK)
endif()
if(NOT ENGINE_TARGET STREQUAL "MAGISK")
    message(FATAL_ERROR "ENGINE_TARGET=${ENGINE_TARGET}: this project builds the Magisk module only")
endif()
target_compile_definitions(${MODULE_NAME} PRIVATE ENGINE_TARGET_${ENGINE_TARGET}=1)
target_include_directories(${MODULE_NAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(${MODULE_NAME} PRIVATE "${REPO_ROOT}")
target_link_libraries(${MODULE_NAME} lsplant_static)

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
# No libEGL/libGLESv3/libandroid here: the Zygisk companion (a root process
# outside any app) loads this library as well and cannot resolve them.
# gl_runtime.h sends the engine's EGL/GLES/libandroid calls through pointers resolved in
# the game process (ENGINE_RUNTIME_GL in target.h).
target_compile_options(${MODULE_NAME} PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${REPO_ROOT}/engine/gl_runtime.h>")
set_source_files_properties("${REPO_ROOT}/engine/gl_runtime.cpp" PROPERTIES COMPILE_DEFINITIONS ENGINE_GL_RUNTIME_IMPL=1)
# It searches every pair of game frames: far too slow without optimization, as
# in a debug build.
set_source_files_properties(
    "${REPO_ROOT}/engine/framegen/cpu_motion.cpp"
    "${REPO_ROOT}/engine/framegen/cpu_camera.cpp"
    "${REPO_ROOT}/engine/framegen/cpu_occlusion.cpp"
    "${REPO_ROOT}/engine/framegen/crew.cpp"
    PROPERTIES COMPILE_OPTIONS -O2)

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
