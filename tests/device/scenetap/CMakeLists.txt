# SceneTap (shared/native/engine/SceneTap) on the phone's Vulkan driver.
# Needs Android's buffers and vulkan/vulkan.h (Termux: pkg install vulkan-headers).
include(CheckIncludeFileCXX)
set(CMAKE_REQUIRED_INCLUDES ${VULKAN_INCLUDE_DIR})
check_include_file_cxx("vulkan/vulkan.h" SCENETAP_HAVE_VULKAN)
unset(CMAKE_REQUIRED_INCLUDES)
if(NOT SCENETAP_HAVE_VULKAN OR NOT (ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android"))
    return()
endif()

set(SCENE_DIR "${REPO_ROOT}/shared/native/engine/SceneTap")
add_executable(scenetap_device_test main.cpp game.cpp "${SCENE_DIR}/SceneTap.cpp" "${SCENE_DIR}/SceneTapVulkan.cpp"
    "${SCENE_DIR}/SceneTapGles.cpp")
target_include_directories(scenetap_device_test BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../framegen/stub/common")
target_include_directories(scenetap_device_test PRIVATE "${REPO_ROOT}/shared/native/engine")
if(VULKAN_INCLUDE_DIR)
    target_include_directories(scenetap_device_test SYSTEM PRIVATE "${VULKAN_INCLUDE_DIR}")
endif()
target_compile_options(scenetap_device_test PRIVATE -include gl_loader.h -Wall -Wextra)
target_link_libraries(scenetap_device_test PRIVATE framegen_gl_loader ${CMAKE_DL_LIBS})

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} scenetap_device_test CACHE INTERNAL "")
add_test(NAME scenetap COMMAND scenetap_device_test)
set_tests_properties(scenetap PROPERTIES LABELS "device;scenetap" TIMEOUT 300)
