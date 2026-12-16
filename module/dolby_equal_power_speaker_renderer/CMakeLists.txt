cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(speaker_renderer LANGUAGES CXX)
    option(JOC_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/JocNative.cmake)

add_library(speaker_renderer_objects OBJECT
    src/renderer_session.cpp
    src/speaker_layout_lookup.cpp
    src/speaker_trim.cpp
    src/bed_routing.cpp
    src/oamd_math.cpp
    src/isf_parameters.cpp
)
joc_module(speaker_renderer_objects)
target_compile_definitions(speaker_renderer_objects PRIVATE EJOC_STATIC)

# Only the kernel also exports the legacy ejoc_speaker_* C functions in joc_core.
add_library(speaker_renderer STATIC src/speaker_kernel.cpp $<TARGET_OBJECTS:speaker_renderer_objects>)
joc_module(speaker_renderer)
target_compile_definitions(speaker_renderer PRIVATE EJOC_STATIC)

if(JOC_BUILD_SHARED_KERNEL)
    add_library(speaker_renderer_kernel OBJECT src/speaker_kernel.cpp)
    joc_module(speaker_renderer_kernel)
    target_compile_definitions(speaker_renderer_kernel PRIVATE JOC_BUILD_DLL)
endif()

if(JOC_BUILD_TESTS)
    add_executable(speaker_renderer_tests tests/test_speaker_renderer.cpp)
    joc_native_settings(speaker_renderer_tests)
    target_link_libraries(speaker_renderer_tests PRIVATE speaker_renderer)
    add_test(NAME speaker_renderer COMMAND speaker_renderer_tests)

    add_executable(speaker_isf_tests tests/test_speaker_isf.cpp)
    joc_module(speaker_isf_tests)
    target_link_libraries(speaker_isf_tests PRIVATE speaker_renderer)
    add_test(NAME speaker_isf COMMAND speaker_isf_tests)
endif()
