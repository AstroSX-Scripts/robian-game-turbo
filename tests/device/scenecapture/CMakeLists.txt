# SceneCapture (engine/scenecapture) on the phone's Vulkan driver.
# Needs Android's buffers and vulkan/vulkan.h (Termux: pkg install vulkan-headers).
include(CheckIncludeFileCXX)
set(CMAKE_REQUIRED_INCLUDES ${VULKAN_INCLUDE_DIR})
check_include_file_cxx("vulkan/vulkan.h" SCENECAPTURE_HAVE_VULKAN)
unset(CMAKE_REQUIRED_INCLUDES)
if(NOT SCENECAPTURE_HAVE_VULKAN OR NOT (ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android"))
    return()
endif()

set(SCENE_DIR "${REPO_ROOT}/engine/scenecapture")
add_executable(scenecapture_device_test main.cpp game.cpp "${SCENE_DIR}/scenecapture.cpp" "${SCENE_DIR}/vulkan.cpp"
    "${SCENE_DIR}/gles.cpp")
target_include_directories(scenecapture_device_test BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../framegen/stub/common")
target_include_directories(scenecapture_device_test PRIVATE "${REPO_ROOT}/engine")
if(VULKAN_INCLUDE_DIR)
    target_include_directories(scenecapture_device_test SYSTEM PRIVATE "${VULKAN_INCLUDE_DIR}")
endif()
target_compile_options(scenecapture_device_test PRIVATE -include gl_loader.h -Wall -Wextra)
target_link_libraries(scenecapture_device_test PRIVATE framegen_gl_loader ${CMAKE_DL_LIBS})

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} scenecapture_device_test CACHE INTERNAL "")
add_test(NAME scenecapture COMMAND scenecapture_device_test)
set_tests_properties(scenecapture PROPERTIES LABELS "device;scenecapture" TIMEOUT 300)
