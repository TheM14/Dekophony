cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(joc_rebuilder LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)
dekophony_add_eac3_reader()
find_package(Threads REQUIRED)
if(NOT TARGET emdf_parser)
    add_subdirectory(../emdf emdf)
endif()
if(NOT TARGET oamd_parser)
    add_subdirectory(../oamd oamd)
endif()

# These objects are the same for static users and for the legacy C ABI.
add_library(joc_rebuilder_objects OBJECT
    src/rebuilder.cpp
    src/metadata_inspection.cpp
    src/kernel_adapter.cpp
    src/bitstream/bed_layout.cpp
    src/bitstream/joc_container.cpp
    src/bitstream/joc_parser.cpp
)
dekophony_module(joc_rebuilder_objects)
target_link_libraries(joc_rebuilder_objects PRIVATE dekophony_eac3_reader emdf_parser oamd_parser)
target_compile_definitions(joc_rebuilder_objects PRIVATE EJOC_STATIC)

# Both ABIs use the same compiled reconstruction kernel.
if(MSVC)
    set_source_files_properties(src/reconstruction_kernel.cpp PROPERTIES COMPILE_OPTIONS "/wd4324")
endif()
add_library(joc_rebuilder STATIC src/reconstruction_kernel.cpp
    $<TARGET_OBJECTS:joc_rebuilder_objects>
    $<TARGET_OBJECTS:dekophony_eac3_reader>
    $<TARGET_OBJECTS:dekophony_eac3_syntax>
    $<TARGET_OBJECTS:emdf_parser_objects>
    $<TARGET_OBJECTS:oamd_parser_objects>
)
dekophony_module(joc_rebuilder)
target_compile_definitions(joc_rebuilder PRIVATE EJOC_STATIC)
target_link_libraries(joc_rebuilder PUBLIC Threads::Threads)

dekophony_shared_module(dekophony_joc joc_rebuilder src/joc_api.cpp
    dekophony_core_pcm.h dekophony_object_audio.h dekophony_core.h dekophony_input.h dekophony_version.h)
target_compile_definitions(dekophony_joc PRIVATE EJOC_STATIC)
target_link_libraries(dekophony_joc PRIVATE emdf_parser)

if(DEKOPHONY_BUILD_TESTS)
    add_executable(joc_rebuilder_tests tests/test_rebuilder.cpp)
    dekophony_native_settings(joc_rebuilder_tests)
    target_link_libraries(joc_rebuilder_tests PRIVATE joc_rebuilder)
    add_test(NAME rebuilder COMMAND joc_rebuilder_tests)
endif()
