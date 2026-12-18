cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(eac3_decoder LANGUAGES CXX)
    option(DEKOPHONY_BUILD_TESTS "Build the component tests" ON)
    enable_testing()
endif()
include(../../cmake/DekophonyNative.cmake)
dekophony_add_eac3_reader()

add_library(eac3_decoder STATIC
    src/file_input.cpp
    src/ffmpeg/process.cpp
    src/eac3_raw.cpp
    src/eac3_parser.cpp
    src/eac3_quantization.cpp
    src/eac3_transform.cpp
    src/eac3_render.cpp
    src/eac3_demux.cpp
    src/mp4_demux.cpp
    src/matroska_demux.cpp
    src/mpeg_ts_demux.cpp
    $<TARGET_OBJECTS:dekophony_eac3_reader>
)
dekophony_module(eac3_decoder)
dekophony_use_utf8_paths(eac3_decoder)
dekophony_shared_module(dekophony_eac3 eac3_decoder src/eac3_api.cpp dekophony_core_pcm.h)

if(DEKOPHONY_BUILD_TESTS)
    add_executable(eac3_raw_tests tests/test_raw.cpp)
    dekophony_native_settings(eac3_raw_tests)
    target_include_directories(eac3_raw_tests PRIVATE src)
    target_link_libraries(eac3_raw_tests PRIVATE eac3_decoder)
    add_test(NAME decoder_math COMMAND eac3_raw_tests)
    set(DEKOPHONY_EAC3_VECTORS "" CACHE PATH "Optional E-AC-3 reference vector directory")
    if(DEKOPHONY_EAC3_VECTORS)
        add_test(NAME decoder_vectors COMMAND eac3_raw_tests "${DEKOPHONY_EAC3_VECTORS}")
    endif()

    add_executable(eac3_demux_tests tests/test_demux.cpp)
    dekophony_native_settings(eac3_demux_tests)
    target_link_libraries(eac3_demux_tests PRIVATE eac3_decoder)
    add_test(NAME demux COMMAND eac3_demux_tests)
    set(DEKOPHONY_CONTAINER_VECTORS "" CACHE PATH "Optional E-AC-3 container vector directory")
    if(DEKOPHONY_CONTAINER_VECTORS)
        add_test(NAME demux_vectors COMMAND eac3_demux_tests "${DEKOPHONY_CONTAINER_VECTORS}")
    endif()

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
