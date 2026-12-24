# The whole engine, hooks included, under small games of every kind (see README.md).
include(CheckIncludeFileCXX)
check_include_file_cxx("vulkan/vulkan.h" RENDER_HAVE_VULKAN)
if(NOT RENDER_HAVE_VULKAN OR NOT (ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android"))
    message(STATUS "render suite left out: it needs Android and vulkan-headers")
    return()
endif()

set(ENGINE_ROOT "${REPO_ROOT}/shared/native/engine")
set(HOST_ROOT "${REPO_ROOT}/third_party/blackbox/Bcore/src/main/cpp")
file(STRINGS "${ENGINE_ROOT}/SOURCES.txt" ENGINE_FILES)
list(TRANSFORM ENGINE_FILES PREPEND "${ENGINE_ROOT}/")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(RENDER_ABI arm64-v8a)
    set(SYSTEM_LIBS /system/lib64)
    set(RENDER_TARGET aarch64-linux-android30)
else()
    set(RENDER_ABI armeabi-v7a)
    set(SYSTEM_LIBS /system/lib)
    set(RENDER_TARGET armv7a-linux-androideabi30)
endif()

# One library for both ways in: the test program, and Java for Android's own UI.
add_library(render_engine SHARED main.cpp screen.cpp gles.cpp vulkan.cpp "${HOST_ROOT}/Utils/HookGate.cpp" ${ENGINE_FILES})
target_include_directories(render_engine PRIVATE "${HOST_ROOT}/Dobby" "${HOST_ROOT}" "${REPO_ROOT}/shared/native" "${ENGINE_ROOT}" "${ENGINE_ROOT}/MotionBlur")
target_compile_definitions(render_engine PRIVATE RGT_TARGET_VIRTUAL=1)
target_compile_options(render_engine PRIVATE --target=${RENDER_TARGET} -include "${CMAKE_CURRENT_SOURCE_DIR}/platform.h")
target_link_options(render_engine PRIVATE --target=${RENDER_TARGET})
# The phone's own libraries by path: Termux has others (Mesa) under the same names.
target_link_libraries(render_engine PRIVATE "${HOST_ROOT}/Dobby/${RENDER_ABI}/libdobby.a"
    ${SYSTEM_LIBS}/libEGL.so ${SYSTEM_LIBS}/libGLESv3.so ${SYSTEM_LIBS}/libandroid.so ${SYSTEM_LIBS}/libmediandk.so
    ${SYSTEM_LIBS}/liblog.so z dl)
target_link_options(render_engine PRIVATE -Wl,--allow-shlib-undefined)
add_executable(render_device_test start.cpp)
target_link_libraries(render_device_test PRIVATE render_engine)

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} render_device_test CACHE INTERNAL "")
add_test(NAME render COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/run.sh" "${CMAKE_BINARY_DIR}")
set_tests_properties(render PROPERTIES LABELS "device;render" TIMEOUT 1800)
