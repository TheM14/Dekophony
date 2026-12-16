cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(rosella_binaural_renderer LANGUAGES CXX)
    option(JOC_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/JocNative.cmake)
add_subdirectory(src/simd)

add_library(rosella_binaural_renderer STATIC
    src/rosella_renderer.cpp
    src/rosella_model.cpp
    src/rosella_bank.cpp
    src/captured_filterbank.cpp
    src/public_filterbank.cpp
    src/public_filterbank_tables.cpp
    src/position_timeline.cpp
    src/fft.cpp
    $<TARGET_OBJECTS:rosella_simd>
)
joc_module(rosella_binaural_renderer)
joc_use_utf8_paths(rosella_binaural_renderer)
joc_use_shared_object(rosella_binaural_renderer joc_mini_json core/foundation/mini_json.cpp)
joc_use_shared_object(rosella_binaural_renderer joc_sha256 core/foundation/sha256.cpp)

if(JOC_BUILD_TESTS)
    add_executable(joc_rosella_filterbank_tests tests/test_rosella_filterbank.cpp)
    joc_module(joc_rosella_filterbank_tests)
    target_link_libraries(joc_rosella_filterbank_tests PRIVATE rosella_binaural_renderer)
    add_test(NAME rosella_filterbank COMMAND joc_rosella_filterbank_tests)

    add_executable(rosella_binaural_tests tests/test_rosella_binaural.cpp)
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
