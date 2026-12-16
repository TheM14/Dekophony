cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(eac3_decoder LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)
include(cmake/SyncframeReader.cmake)

add_library(eac3_decoder STATIC
    src/file_input.cpp
    src/ffmpeg/process.cpp
    $<TARGET_OBJECTS:dekophony_eac3_reader>
)
dekophony_module(eac3_decoder)
dekophony_use_utf8_paths(eac3_decoder)
dekophony_shared_module(dekophony_eac3 eac3_decoder src/eac3_api.cpp dekophony_core_pcm.h)

if(DEKOPHONY_BUILD_TESTS)
    add_executable(eac3_decoder_tests tests/test_decoder.cpp)
    dekophony_native_settings(eac3_decoder_tests)
    target_link_libraries(eac3_decoder_tests PRIVATE eac3_decoder)
    add_test(NAME decoder_pcm COMMAND eac3_decoder_tests)

    find_program(DEKOPHONY_TEST_FFMPEG ffmpeg)
    if(DEKOPHONY_TEST_FFMPEG)
        add_test(NAME decoder_fixture COMMAND "${DEKOPHONY_TEST_FFMPEG}"
            -hide_banner -loglevel error -y -f lavfi
            -i "aevalsrc=0.2*sin(2*PI*440*t)|0|0|0|0|0:s=48000:c=5.1(side)"
            -frames:a 4 -c:a eac3 -b:a 640k decoder_fixture.eac3)
        set_tests_properties(decoder_fixture PROPERTIES FIXTURES_SETUP encoded_pcm)
        add_test(NAME decoder_ffmpeg COMMAND eac3_decoder_tests decoder_fixture.eac3)
        set_tests_properties(decoder_ffmpeg PROPERTIES FIXTURES_REQUIRED encoded_pcm
            ENVIRONMENT "FFMPEG=${DEKOPHONY_TEST_FFMPEG}")
    endif()
endif()
