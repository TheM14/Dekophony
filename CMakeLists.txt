cmake_minimum_required(VERSION 3.20)

# The product version lives in include/dekophony_version.h so that the CMake build, the
# MSBuild kernel the foobar2000 component vendors and the release workflow all read
# the same numbers instead of keeping a copy each; parse it rather than repeat it.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/dekophony_version.h" DEKOPHONY_VERSION_LINES
     REGEX "#define DEKOPHONY_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(_dekophony_part MAJOR MINOR PATCH)
    foreach(_dekophony_line IN LISTS DEKOPHONY_VERSION_LINES)
        if(_dekophony_line MATCHES "#define DEKOPHONY_VERSION_${_dekophony_part} ([0-9]+)")
            set(DEKOPHONY_VERSION_${_dekophony_part} "${CMAKE_MATCH_1}")
        endif()
    endforeach()
endforeach()
if(NOT DEKOPHONY_VERSION_MAJOR MATCHES "^[0-9]+$" OR NOT DEKOPHONY_VERSION_MINOR MATCHES "^[0-9]+$"
   OR NOT DEKOPHONY_VERSION_PATCH MATCHES "^[0-9]+$")
    message(FATAL_ERROR "include/dekophony_version.h does not declare a numeric version")
endif()
project(Dekophony VERSION "${DEKOPHONY_VERSION_MAJOR}.${DEKOPHONY_VERSION_MINOR}.${DEKOPHONY_VERSION_PATCH}"
        LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Products
#   dekophony          CLI, linked to the core C API
#   dekophony_core     file and stream orchestration, WAV output and legacy C ABI
#   DEKOPHONY_MODULES  six independently callable libraries linked by the core
#
# Options
#   DEKOPHONY_BUILD_TESTS     unit tests (CTest), on by default
#   DEKOPHONY_BUILD_DEVTOOLS  in-tree verification tools, off: those sources live in
#                       devtools/, which is not part of the repository
#   DEKOPHONY_ENABLE_AVX2     build the runtime-dispatched AVX2 kernels, on by default
#   DEKOPHONY_ENABLE_AVX512   build the runtime-dispatched AVX-512 kernels, on by default
#
# Only the MSVC toolchain is validated locally; other platforms are built by CI.
# The floating-point flags of the original native library are preserved on
# purpose: /fp:precise on MSVC, -fno-fast-math elsewhere, and a static CRT so
# that no redistributable is required.
# ---------------------------------------------------------------------------

option(DEKOPHONY_BUILD_TESTS "Build the unit tests" ON)
option(DEKOPHONY_BUILD_DEVTOOLS "Build the in-tree verification tools (needs devtools/)" OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

# Ninja learns MSVC's header dependencies by parsing the compiler's /showIncludes
# notes, and it only recognises the prefix it is told about.  A localized MSVC
# prints a translated prefix, and when CMake cannot detect it the notes are
# silently dropped: the build then reuses stale objects after a header changes and
# produces a binary that does not match its sources -- wrong, not just slow.  This
# only warns, because supplying the value is not always possible either: it has to
# survive the cache code page to be usable, and a build driver can compensate more
# reliably by dropping objects when a header is newer than they are.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND NOT CMAKE_CL_SHOWINCLUDES_PREFIX)
    message(WARNING
        "No /showIncludes prefix was detected, so Ninja will not track header "
        "dependencies and a header change will not rebuild what includes it.  "
        "Configure with -DCMAKE_CL_SHOWINCLUDES_PREFIX=<the text MSVC prints in "
        "front of each included file>, or make sure the compiler emits its "
        "messages in the language CMake probes for.")
endif()

include(cmake/DekophonyNative.cmake)
if(DEKOPHONY_BUILD_TESTS)
    enable_testing()
endif()
set(DEKOPHONY_BUILD_FRAMEWORK ON)
add_subdirectory(module/eac3_decoder)
add_subdirectory(module/emdf)
add_subdirectory(module/oamd)
add_subdirectory(module/joc_rebuilder)
add_subdirectory(module/multichannel_pcm)
add_subdirectory(module/dolby_equal_power_speaker_renderer)
add_subdirectory(module/rosella_binaural_renderer)
add_subdirectory(module/atmos_master_exporter)

set(DEKOPHONY_MODULES dekophony_eac3 dekophony_joc dekophony_multichannel_pcm
    dekophony_equal_power dekophony_rosella dekophony_atmos_master)

set(DEKOPHONY_INTERNAL_SOURCES
    core/atmos_backend.cpp
    core/binaural_backend.cpp
    core/eac3_backend.cpp
    core/joc_backend.cpp
    core/speaker_backend.cpp
    core/foundation/status.cpp
    core/stream/stream.cpp
    core/task/task.cpp
    core/task/event_bus.cpp
    core/task/wav_writer.cpp
)

# Internal tests and local probes can call the C++ pipeline directly.
# The installed CLI only uses the C boundary of dekophony_core.
set(DEKOPHONY_CORE_TARGETS dekophony_core)
if(DEKOPHONY_BUILD_TESTS OR DEKOPHONY_BUILD_DEVTOOLS)
    add_library(dekophony_core_impl STATIC ${DEKOPHONY_INTERNAL_SOURCES})
    target_include_directories(dekophony_core_impl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")
    target_link_libraries(dekophony_core_impl PUBLIC ${DEKOPHONY_MODULES} Threads::Threads)
    target_compile_definitions(dekophony_core_impl PUBLIC EJOC_STATIC)
    list(APPEND DEKOPHONY_CORE_TARGETS dekophony_core_impl)
endif()

add_library(dekophony_core SHARED
    core/api/dekophony_api.cpp
    core/api/frontend_io.cpp
    core/api/dekophony_stream_api.cpp
    core/api/dekophony_task_api.cpp
    core/api/joc_legacy.cpp
    core/api/speaker_legacy.cpp
    ${DEKOPHONY_INTERNAL_SOURCES}
)
target_include_directories(dekophony_core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core"
)
target_compile_definitions(dekophony_core PRIVATE DEKOPHONY_BUILD_DLL)
target_link_libraries(dekophony_core PRIVATE Threads::Threads ${DEKOPHONY_MODULES})
set_target_properties(dekophony_core PROPERTIES
    OUTPUT_NAME "dekophony_core"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    POSITION_INDEPENDENT_CODE YES
)

# File reports use these utilities independently of the chosen renderer.
foreach(target IN LISTS DEKOPHONY_CORE_TARGETS)
    dekophony_use_utf8_paths(${target})
    dekophony_use_shared_object(${target} dekophony_mini_json core/foundation/mini_json.cpp)
    dekophony_use_shared_object(${target} dekophony_sha256 core/foundation/sha256.cpp)
endforeach()

# The executable and CLI tests share only frontend sources. All DSP and
# final WAV packing stay behind the C entry points in the shared library.
add_library(dekophony_cli_support OBJECT
    core/cli/platform.cpp
    core/cli/multichannel/pcm_resampler.cpp
    core/cli/multichannel/wav_pcm.cpp)
dekophony_component(dekophony_cli_support)
if(WIN32)
    target_link_libraries(dekophony_cli_support INTERFACE shell32)
endif()

add_executable(dekophony
    core/cli/dekophony.cpp
    core/cli/help.cpp
    core/cli/pipe_input.cpp
    core/cli/multichannel/render_wav.cpp)
target_link_libraries(dekophony PRIVATE dekophony_cli_support dekophony_eac3_reader dekophony_core)
dekophony_use_utf8_paths(dekophony)
target_include_directories(dekophony PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")

# The install tree keeps the CLI in bin/ with the shared library next to it in
# lib/, while the packaged archive puts the CLI at its root with the same lib/
# below.  ELF and Mach-O strip the build rpath on install, so both relative
# lookups are recorded here or the CLI cannot find the library in one of them.
if(UNIX)
    if(APPLE)
        set_target_properties(dekophony_core PROPERTIES INSTALL_RPATH "@loader_path")
        set_target_properties(dekophony PROPERTIES
            INSTALL_RPATH "@loader_path/lib;@loader_path/../lib")
    else()
        set_target_properties(dekophony_core PROPERTIES INSTALL_RPATH "$ORIGIN")
        set_target_properties(dekophony PROPERTIES
            INSTALL_RPATH "$ORIGIN/lib;$ORIGIN/../lib")
    endif()
endif()

if(DEKOPHONY_BUILD_TESTS)
    add_executable(dekophony_tests tests/test_core.cpp
        tests/support/io/process.cpp
        tests/support/io/hdf5.cpp
        tests/support/io/inflate.cpp
        tests/support/io/npy.cpp
        tests/support/io/npy_writer.cpp
        tests/support/io/zip_reader.cpp)
    # The stream tests reach the core the shared library exports, so the static
    # library alone is not enough to link them.
    # Resolve the low-level C kernels from the static archives before the DLL import library.
    # Only the internal tests inspect Rosella model parsing and filterbank tables directly.
    target_link_libraries(dekophony_tests PRIVATE dekophony_cli_support dekophony_core_impl
        joc_rebuilder eac3_decoder emdf_parser oamd_parser dolby_equal_power_speaker_renderer
        rosella_binaural_renderer atmos_master_exporter dekophony_core)
    target_include_directories(dekophony_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core"
        module/eac3_decoder/src
        module/joc_rebuilder/src
        module/dolby_equal_power_speaker_renderer/src
        module/rosella_binaural_renderer/src
        module/atmos_master_exporter/src
        module/emdf/include module/oamd/include)
    add_test(NAME core COMMAND dekophony_tests)
    add_test(NAME cli_version COMMAND dekophony --version)
    add_test(NAME cli_help COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:dekophony>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_help.cmake")
    add_test(NAME cli_wav COMMAND dekophony_tests --wav-cli "$<TARGET_FILE:dekophony>"
        "${DEKOPHONY_TEST_ROSELLA_MODEL}")
    add_test(NAME cli_pipe COMMAND dekophony_tests --pipe-cli "$<TARGET_FILE:dekophony>"
        "${CMAKE_CURRENT_BINARY_DIR}/module/eac3_decoder/decoder_fixture.eac3")
    set_tests_properties(cli_pipe PROPERTIES FIXTURES_REQUIRED encoded_pcm)
    set_tests_properties(cli_version PROPERTIES PASS_REGULAR_EXPRESSION
        "^dekophony ${PROJECT_VERSION} [(]dekophony_core ABI [0-9]+[)]")
    if(DEKOPHONY_TEST_ROSELLA_MODEL)
        add_test(NAME stream_binaural_reset
            COMMAND dekophony_tests --binaural-reset "${DEKOPHONY_TEST_ROSELLA_MODEL}")
    endif()
    add_executable(dekophony_object_audio_tests tests/test_object_audio_abi.cpp)
    dekophony_component(dekophony_object_audio_tests)
    add_test(NAME object_audio_abi COMMAND dekophony_object_audio_tests)
    add_executable(dekophony_object_stream_tests tests/test_object_stream.c)
    dekophony_native_settings(dekophony_object_stream_tests)
    target_link_libraries(dekophony_object_stream_tests PRIVATE dekophony_core)
    add_test(NAME object_stream COMMAND dekophony_object_stream_tests)
    add_executable(dekophony_module_tests tests/test_module_chain.c)
    dekophony_native_settings(dekophony_module_tests)
    target_link_libraries(dekophony_module_tests PRIVATE ${DEKOPHONY_MODULES})
    add_test(NAME module_chain COMMAND dekophony_module_tests)
    # Exercise the public module ABIs, without linking the orchestration library.
    add_executable(dekophony_bench tests/benchmark/modules.cpp tests/benchmark/runner.cpp)
    dekophony_component(dekophony_bench)
    dekophony_use_shared_object(dekophony_bench dekophony_sha256 core/foundation/sha256.cpp)
    target_link_libraries(dekophony_bench PRIVATE ${DEKOPHONY_MODULES} ${CMAKE_DL_LIBS})
    function(dekophony_benchmark name module)
        add_test(NAME benchmark_${name}
            COMMAND dekophony_bench ${name} "$<TARGET_FILE:${module}>" ${ARGN})
        set_tests_properties(benchmark_${name} PROPERTIES LABELS benchmark RUN_SERIAL TRUE)
    endfunction()
    dekophony_benchmark(pcm dekophony_multichannel_pcm)
    dekophony_benchmark(joc dekophony_joc)
    dekophony_benchmark(speaker dekophony_equal_power)
    dekophony_benchmark(adm dekophony_atmos_master)
    dekophony_benchmark(damf dekophony_atmos_master)
    if(DEKOPHONY_TEST_ROSELLA_MODEL)
        dekophony_benchmark(rosella_public dekophony_rosella "${DEKOPHONY_TEST_ROSELLA_MODEL}")
        dekophony_benchmark(rosella_captured dekophony_rosella "${DEKOPHONY_TEST_ROSELLA_MODEL}")
    endif()
    add_dependencies(dekophony_bench eac3_raw_tests)
    dekophony_benchmark(eac3 dekophony_eac3)
    set_tests_properties(benchmark_eac3 PROPERTIES FIXTURES_REQUIRED encoded_pcm
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/module/eac3_decoder")
    # The public headers must stay valid C and C++: these targets exist to prove it.
    add_library(dekophony_headers_c OBJECT tests/test_headers.c)
    target_link_libraries(dekophony_headers_c PRIVATE dekophony_core ${DEKOPHONY_MODULES})
    add_library(dekophony_headers_cpp OBJECT tests/test_headers.cpp)
    target_link_libraries(dekophony_headers_cpp PRIVATE dekophony_core ${DEKOPHONY_MODULES})
endif()

if(DEKOPHONY_BUILD_DEVTOOLS)
    add_executable(dekophony_dump devtools/dekophony_dump/main.cpp)
    target_link_libraries(dekophony_dump PRIVATE dekophony_core dekophony_core_impl)
    target_include_directories(dekophony_dump PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")
    # Rosella model probe: the C++ side of devtools/checks/check_rosella.py.
    add_executable(dekophony_rosella_probe devtools/rosella_probe/main.cpp)
    target_link_libraries(dekophony_rosella_probe PRIVATE dekophony_core_impl rosella_binaural_renderer)
    target_include_directories(dekophony_rosella_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core")
    # Probe for the streaming surface: the acceptance harness and the usage
    # example for dekophony_stream.h.  Not shipped: a player integrates the library.
    add_executable(dekophony_stream_probe devtools/dekophony_stream/main.cpp)
    target_link_libraries(dekophony_stream_probe PRIVATE dekophony_core)
endif()

set(DEKOPHONY_NATIVE_TARGETS ${DEKOPHONY_CORE_TARGETS} dekophony)
if(DEKOPHONY_BUILD_TESTS)
    list(APPEND DEKOPHONY_NATIVE_TARGETS dekophony_tests
         dekophony_headers_c dekophony_headers_cpp)
endif()
foreach(target IN LISTS DEKOPHONY_NATIVE_TARGETS)
    dekophony_native_settings(${target})
endforeach()
if(MSVC)
    target_link_options(dekophony_core PRIVATE /INCREMENTAL:NO /OPT:REF /OPT:ICF)
    target_link_options(dekophony PRIVATE /INCREMENTAL:NO)
endif()

set(DEKOPHONY_CORE_HEADERS
    include/dekophony_input.h
    include/dekophony_core.h
    include/dekophony_stream.h
    include/dekophony_version.h
    include/eac3joc_core.h)
target_sources(dekophony_core PRIVATE ${DEKOPHONY_CORE_HEADERS})
install(FILES ${DEKOPHONY_CORE_HEADERS} include/dekophony_core_pcm.h
    include/dekophony_object_audio.h DESTINATION include)
install(FILES include/dekophony/call.h include/dekophony/error.h DESTINATION include/dekophony)
install(TARGETS dekophony_core dekophony
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
