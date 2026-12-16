cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(rosella_binaural_renderer LANGUAGES CXX)
    option(JOC_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/JocNative.cmake)
if(NOT TARGET joc_simd)
    add_subdirectory(../simd simd)
endif()

add_library(rosella_binaural_renderer STATIC
    rosella_renderer.cpp
    rosella_model.cpp
    rosella_bank.cpp
    rosella_filterbank.cpp
    public_filterbank.cpp
    kernel_tables.cpp
    ../timeline/position_timeline.cpp
    ../foundation/fft.cpp
    ../foundation/mini_json.cpp
    ../foundation/sha256.cpp
    $<TARGET_OBJECTS:joc_simd>
)
joc_component(rosella_binaural_renderer)
joc_use_utf8_paths(rosella_binaural_renderer)

if(JOC_BUILD_TESTS)
    add_executable(joc_rosella_filterbank_tests ../../tests/test_rosella_filterbank.cpp)
    joc_component(joc_rosella_filterbank_tests)
    target_link_libraries(joc_rosella_filterbank_tests PRIVATE rosella_binaural_renderer)
    add_test(NAME rosella_filterbank COMMAND joc_rosella_filterbank_tests)

    add_executable(rosella_binaural_tests ../../tests/test_rosella_binaural.cpp)
    joc_native_settings(rosella_binaural_tests)
    target_link_libraries(rosella_binaural_tests PRIVATE rosella_binaural_renderer)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/truncated.personalized_headphone"
        CONTENT [=[{"personalized_hrtf":{"virtualizer_parameters":{"rosella_coefficients":[28786,0,1,1,0]}}}]=])
    add_test(NAME rosella_contract COMMAND rosella_binaural_tests)
    set(JOC_TEST_ROSELLA_MODEL "" CACHE FILEPATH "Optional .personalized_headphone for rendering tests")
    if(JOC_TEST_ROSELLA_MODEL)
        add_test(NAME rosella_render COMMAND rosella_binaural_tests "${JOC_TEST_ROSELLA_MODEL}")
    endif()
endif()
