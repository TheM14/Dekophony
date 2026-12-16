cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(atmos_master_exporter LANGUAGES CXX)
    option(JOC_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/JocNative.cmake)

add_library(atmos_master_exporter STATIC
    src/master_exporter.cpp
    src/master_pcm_spool.cpp
    src/adm_metadata.cpp
    src/adm_tracks.cpp
    src/adm_writer.cpp
    src/damf_metadata.cpp
    src/damf_writer.cpp
)
joc_module(atmos_master_exporter)
joc_use_utf8_paths(atmos_master_exporter)

if(JOC_BUILD_TESTS)
    add_executable(joc_export_tests tests/test_master_export.cpp)
    joc_native_settings(joc_export_tests)
    target_link_libraries(joc_export_tests PRIVATE atmos_master_exporter)
    add_test(NAME master_export COMMAND joc_export_tests)
endif()
