# Frame generation tests (engine/framegen) on the phone's GPU.
set(ENGINE_DIR "${REPO_ROOT}/engine/framegen")

# Headers for builds without the system GLES headers (Termux has them through
# the NDK sysroot; a Linux host may not): -DKHRONOS_INCLUDE_DIR=...
set(KHRONOS_INCLUDE_DIR "" CACHE PATH "Directory with EGL/, GLES2/, GLES3/ and KHR/ headers, if not in the toolchain")
# Vulkan headers are optional (driver.vulkan_loads lists the GPU with them).
set(VULKAN_INCLUDE_DIR "" CACHE PATH "Directory with vulkan/vulkan.h, if not in the toolchain")

# Calls into EGL/GLES go through pointers the loader fills by dlopen of the
# system driver; this keeps Termux's own libEGL (Mesa) out whatever
# LD_LIBRARY_PATH says.
add_library(framegen_gl_loader STATIC gl/gl_loader.cpp)
target_include_directories(framegen_gl_loader PUBLIC gl)
if(KHRONOS_INCLUDE_DIR)
    target_include_directories(framegen_gl_loader SYSTEM PUBLIC "${KHRONOS_INCLUDE_DIR}")
endif()
target_link_libraries(framegen_gl_loader PUBLIC ${CMAKE_DL_LIBS})

add_executable(framegen_device_test
    harness/main.cpp
    harness/fgtest.cpp
    harness/env.cpp
    harness/clock.cpp
    harness/source.cpp
    harness/pipeline.cpp
    harness/engine_stubs.cpp
    scenes/gpu_scene.cpp
    scenes/cpu_scenes.cpp
    harness/thermal.cpp
    tests/driver.cpp
    tests/quality.cpp
    tests/scene.cpp
    tests/upscale.cpp
    tests/latency.cpp
    tests/perf.cpp
    tests/contention.cpp
    tests/pacing.cpp
    tests/stability.cpp
    tests/thermal.cpp
    tests/report.cpp
    "${ENGINE_DIR}/interpolator.cpp"
    "${ENGINE_DIR}/gpu_util.cpp"
    "${ENGINE_DIR}/ingest.cpp"
    "${ENGINE_DIR}/search.cpp"
    "${ENGINE_DIR}/analyze.cpp"
    "${ENGINE_DIR}/draw.cpp"
    "${ENGINE_DIR}/cpu_motion.cpp"
    "${ENGINE_DIR}/cpu_camera.cpp"
    "${ENGINE_DIR}/cpu_occlusion.cpp"
    "${ENGINE_DIR}/crew.cpp"
    "${ENGINE_DIR}/../low_latency.cpp")
# stub/common shadows <android/log.h> so the engine's log lines go to the
# terminal; stub/host adds the Android headers a Linux host lacks.
target_include_directories(framegen_device_test BEFORE PRIVATE stub/common)
if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_include_directories(framegen_device_test BEFORE PRIVATE stub/host)
endif()
target_include_directories(framegen_device_test PRIVATE harness scenes "${ENGINE_DIR}")
if(VULKAN_INCLUDE_DIR)
    target_include_directories(framegen_device_test SYSTEM PRIVATE "${VULKAN_INCLUDE_DIR}")
endif()
target_compile_options(framegen_device_test PRIVATE -include gl_loader.h -Wall -Wextra)
find_package(Threads REQUIRED)
target_link_libraries(framegen_device_test PRIVATE framegen_gl_loader Threads::Threads)

# The pacing unit test of the engine, built for the phone too (pure C++).
# It checks with assert(), so NDEBUG is taken off.
add_executable(framegen_pacing_test
    "${REPO_ROOT}/blackbox/Bcore/src/test/cpp/framegen_v2_pacing_test.cpp")
target_compile_options(framegen_pacing_test PRIVATE -UNDEBUG)

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} framegen_device_test framegen_pacing_test CACHE INTERNAL "")

# One ctest entry per group, so a failure points at the group.
add_test(NAME framegen.pacing_unit COMMAND framegen_pacing_test)
foreach(group driver quality scene upscale perf contention latency pacing stability thermal)
    add_test(NAME framegen.${group} COMMAND framegen_device_test --group=${group})
endforeach()
set_tests_properties(framegen.pacing_unit PROPERTIES LABELS "device;framegen")
foreach(group driver quality scene upscale perf contention latency pacing stability thermal)
    set_tests_properties(framegen.${group} PROPERTIES LABELS "device;framegen" TIMEOUT 3600)
endforeach()
