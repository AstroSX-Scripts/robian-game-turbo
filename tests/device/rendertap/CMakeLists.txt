# RenderTap (shared/native/engine/RenderTap) on the phone's GPU: the black
# hole test scene drawn through RenderTap's wrappers. Uses the frame
# generation suite's driver loader (framegen_gl_loader).
set(TAP_DIR "${REPO_ROOT}/shared/native/engine/RenderTap")

set(TAP_SOURCES
    main.cpp
    blackhole_scene.cpp
    wrap.cpp
    "${TAP_DIR}/RenderTap.cpp"
    "${TAP_DIR}/RenderTapGles.cpp"
    "${TAP_DIR}/RenderTapEgl.cpp")

# The Vulkan part needs vulkan/vulkan.h (Termux: pkg install vulkan-headers).
include(CheckIncludeFileCXX)
set(CMAKE_REQUIRED_INCLUDES ${VULKAN_INCLUDE_DIR} ${KHRONOS_INCLUDE_DIR})
check_include_file_cxx("vulkan/vulkan.h" RENDERTAP_HAVE_VULKAN)
unset(CMAKE_REQUIRED_INCLUDES)
if(RENDERTAP_HAVE_VULKAN)
    list(APPEND TAP_SOURCES "${TAP_DIR}/RenderTapVulkan.cpp" "${TAP_DIR}/RenderTapVulkanMap.cpp" vulkan_map_checks.cpp)
else()
    list(APPEND TAP_SOURCES vulkan_stub.cpp)
endif()

add_executable(rendertap_device_test ${TAP_SOURCES})
target_include_directories(rendertap_device_test BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../framegen/stub/common")
if(NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_include_directories(rendertap_device_test BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../framegen/stub/host")
endif()
target_include_directories(rendertap_device_test PRIVATE "${REPO_ROOT}/shared/native/engine")
if(VULKAN_INCLUDE_DIR)
    target_include_directories(rendertap_device_test SYSTEM PRIVATE "${VULKAN_INCLUDE_DIR}")
endif()
target_compile_options(rendertap_device_test PRIVATE -Wall -Wextra)
find_package(Threads REQUIRED)
target_link_libraries(rendertap_device_test PRIVATE framegen_gl_loader Threads::Threads)

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} rendertap_device_test CACHE INTERNAL "")
add_test(NAME rendertap COMMAND rendertap_device_test)
set_tests_properties(rendertap PROPERTIES LABELS "device;rendertap" TIMEOUT 600)
