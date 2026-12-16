cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(dolby_equal_power_speaker_renderer LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)

add_library(dolby_equal_power_objects OBJECT
    src/renderer_session.cpp
    src/speaker_layout_lookup.cpp
    src/speaker_trim.cpp
    src/bed_routing.cpp
    src/oamd_math.cpp
    src/isf_parameters.cpp
)
dekophony_module(dolby_equal_power_objects)
target_compile_definitions(dolby_equal_power_objects PRIVATE EJOC_STATIC)

add_library(dolby_equal_power_speaker_renderer STATIC
    src/speaker_kernel.cpp
    $<TARGET_OBJECTS:dolby_equal_power_objects>)
dekophony_module(dolby_equal_power_speaker_renderer)
target_compile_definitions(dolby_equal_power_speaker_renderer PRIVATE EJOC_STATIC)

dekophony_shared_module(dekophony_equal_power dolby_equal_power_speaker_renderer src/equal_power_api.cpp)
target_compile_definitions(dekophony_equal_power PRIVATE EJOC_STATIC)

if(DEKOPHONY_BUILD_TESTS)
    add_executable(dolby_equal_power_renderer_tests tests/test_speaker_renderer.cpp)
    dekophony_native_settings(dolby_equal_power_renderer_tests)
    target_link_libraries(dolby_equal_power_renderer_tests PRIVATE dolby_equal_power_speaker_renderer)
    add_test(NAME dolby_equal_power_speaker_renderer COMMAND dolby_equal_power_renderer_tests)

    add_executable(dolby_equal_power_isf_tests tests/test_speaker_isf.cpp)
    dekophony_module(dolby_equal_power_isf_tests)
    target_link_libraries(dolby_equal_power_isf_tests PRIVATE dolby_equal_power_speaker_renderer)
    add_test(NAME dolby_equal_power_isf COMMAND dolby_equal_power_isf_tests)
endif()
