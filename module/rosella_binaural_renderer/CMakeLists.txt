cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(rosella_binaural_renderer LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)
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
dekophony_module(rosella_binaural_renderer)
dekophony_use_utf8_paths(rosella_binaural_renderer)
dekophony_use_shared_object(rosella_binaural_renderer dekophony_mini_json core/foundation/mini_json.cpp)
dekophony_use_shared_object(rosella_binaural_renderer dekophony_sha256 core/foundation/sha256.cpp)

# Only the C boundary is visible outside the shared library. Both forms
# use the same compiled renderer, including its filterbanks and SIMD dispatch.
add_library(dekophony_rosella SHARED src/rosella_api.cpp include/dekophony_rosella.h)
dekophony_module(dekophony_rosella)
target_compile_definitions(dekophony_rosella PRIVATE DEKOPHONY_BUILD_ROSELLA_DLL)
target_link_libraries(dekophony_rosella PRIVATE rosella_binaural_renderer)
if(WIN32 AND DEKOPHONY_BUILD_SHARED_KERNEL)
    set_target_properties(dekophony_rosella PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
endif()

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    install(TARGETS dekophony_rosella RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
endif()

if(DEKOPHONY_BUILD_TESTS)
    add_executable(dekophony_rosella_filterbank_tests tests/test_rosella_filterbank.cpp)
    dekophony_module(dekophony_rosella_filterbank_tests)
    target_link_libraries(dekophony_rosella_filterbank_tests PRIVATE rosella_binaural_renderer)
    add_test(NAME rosella_filterbank COMMAND dekophony_rosella_filterbank_tests)

    add_executable(rosella_binaural_tests tests/test_rosella_binaural.cpp)
    dekophony_native_settings(rosella_binaural_tests)
    target_link_libraries(rosella_binaural_tests PRIVATE rosella_binaural_renderer)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/truncated.personalized_headphone"
        CONTENT [=[{"personalized_hrtf":{"virtualizer_parameters":{"rosella_coefficients":[28786,0,1,1,0]}}}]=])
    add_test(NAME rosella_contract COMMAND rosella_binaural_tests)

    add_executable(rosella_abi_tests tests/test_rosella_abi.cpp)
    dekophony_native_settings(rosella_abi_tests)
    target_link_libraries(rosella_abi_tests PRIVATE dekophony_rosella rosella_binaural_renderer)
    if(WIN32 AND DEKOPHONY_BUILD_SHARED_KERNEL)
        set_target_properties(rosella_abi_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
    endif()
    add_test(NAME rosella_shared_contract COMMAND rosella_abi_tests)
    set(DEKOPHONY_TEST_ROSELLA_MODEL "" CACHE FILEPATH "Optional .personalized_headphone for rendering tests")
    if(DEKOPHONY_TEST_ROSELLA_MODEL)
        add_test(NAME rosella_render COMMAND rosella_binaural_tests "${DEKOPHONY_TEST_ROSELLA_MODEL}")
        add_test(NAME rosella_shared_render COMMAND rosella_abi_tests "${DEKOPHONY_TEST_ROSELLA_MODEL}")
    endif()
endif()
