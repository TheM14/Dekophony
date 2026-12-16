cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(atmos_master_exporter LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)

add_library(atmos_master_exporter STATIC
    src/master_exporter.cpp
    src/master_pcm_spool.cpp
    src/adm_metadata.cpp
    src/adm_tracks.cpp
    src/adm_writer.cpp
    src/damf_metadata.cpp
    src/damf_writer.cpp
)
dekophony_module(atmos_master_exporter)
dekophony_use_utf8_paths(atmos_master_exporter)
dekophony_shared_module(dekophony_atmos_master atmos_master_exporter src/master_api.cpp)

if(DEKOPHONY_BUILD_TESTS)
    add_executable(dekophony_export_tests tests/test_master_export.cpp)
    dekophony_native_settings(dekophony_export_tests)
    target_link_libraries(dekophony_export_tests PRIVATE atmos_master_exporter)
    add_test(NAME master_export COMMAND dekophony_export_tests)
endif()
