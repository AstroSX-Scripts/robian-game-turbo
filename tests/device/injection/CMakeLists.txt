# The engine's hooks stay visible to a program that looks for them.
if(NOT TARGET render_engine)
    message(STATUS "injection suite left out: it needs the render suite's engine")
    return()
endif()

# The engine as a program gets it: a library loaded while it runs.
add_library(injection_host SHARED host.cpp)
foreach(property INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_OPTIONS)
    get_target_property(value render_engine ${property})
    set_target_properties(injection_host PROPERTIES ${property} "${value}")
endforeach()
target_link_libraries(injection_host PRIVATE render_engine)

# The program that looks: nothing of the engine is linked into it.
add_executable(injection_device_test native.cpp)
target_link_libraries(injection_device_test PRIVATE dl)
add_dependencies(injection_device_test injection_host)

set(DEVICE_TEST_TARGETS ${DEVICE_TEST_TARGETS} injection_device_test CACHE INTERNAL "")
add_test(NAME injection COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/run.sh" "${CMAKE_BINARY_DIR}")
set_tests_properties(injection PROPERTIES LABELS "device;injection" TIMEOUT 300)
