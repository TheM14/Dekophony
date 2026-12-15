cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(atmos_master_exporter LANGUAGES CXX)
    option(JOC_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/JocNative.cmake)

add_library(atmos_master_exporter STATIC
    master_exporter.cpp
    master_pcm.cpp
    adm_metadata.cpp
    adm_tracks.cpp
    adm_writer.cpp
    damf_metadata.cpp
    damf_writer.cpp
)
joc_component(atmos_master_exporter)
joc_use_utf8_paths(atmos_master_exporter)

if(JOC_BUILD_TESTS)
    add_executable(joc_export_tests ../../tests/test_master_export.cpp)
    joc_native_settings(joc_export_tests)
    target_link_libraries(joc_export_tests PRIVATE atmos_master_exporter)
    add_test(NAME master_export COMMAND joc_export_tests)
endif()
