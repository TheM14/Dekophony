# Keep the same floating-point policy and runtime for the DLL, the standalone
# libraries and their test programs. ISA flags stay on individual SIMD sources.
function(dekophony_native_settings target)
    if(MSVC)
        set_property(TARGET ${target} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(${target} PRIVATE
            /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc /GR- /fp:precise
            $<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/Oi>)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -fno-fast-math
            $<$<CONFIG:Release>:-O3>)
    endif()
endfunction()

# Compile shared implementation files once and embed them in each standalone archive.
function(dekophony_use_shared_object target name source)
    if(NOT TARGET ${name})
        add_library(${name} OBJECT "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../${source}")
        dekophony_component(${name})
    endif()
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:${name}>)
endfunction()

# JOC also reads audio block boundaries without linking the PCM backend.
function(dekophony_add_eac3_reader)
    if(NOT TARGET dekophony_eac3_reader)
        set(decoder "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../module/eac3_decoder")
        add_library(dekophony_eac3_reader OBJECT "${decoder}/src/eac3_reader.cpp")
        dekophony_component(dekophony_eac3_reader)
        target_include_directories(dekophony_eac3_reader PUBLIC "${decoder}/include")
        add_library(dekophony_eac3_syntax OBJECT
            "${decoder}/src/eac3_parser.cpp" "${decoder}/src/eac3_quantization.cpp")
        dekophony_component(dekophony_eac3_syntax)
        target_link_libraries(dekophony_eac3_syntax PRIVATE dekophony_eac3_reader)
    endif()
endfunction()

function(dekophony_use_utf8_paths target)
    dekophony_use_shared_object(${target} dekophony_fs_utf8 core/foundation/fs_utf8.cpp)
endfunction()

# Export only the module's public headers. Its src/ stays private to the target.
function(dekophony_module target)
    dekophony_component(${target})
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
endfunction()

function(dekophony_component target)
    dekophony_native_settings(${target})
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../include"
        PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../core")
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE YES
        CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
endfunction()

# The static archive supplies the implementation. Only the C entry points in
# the wrapper are visible to the host. Keep runtime DLLs beside the executables.
function(dekophony_shared_module target implementation source)
    add_library(${target} SHARED ${source})
    dekophony_module(${target})
    target_link_libraries(${target} PRIVATE ${implementation})
    if(WIN32 AND DEKOPHONY_BUILD_FRAMEWORK)
        set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
    endif()
    if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR OR DEKOPHONY_BUILD_FRAMEWORK)
        install(TARGETS ${target} RUNTIME DESTINATION bin LIBRARY DESTINATION lib ARCHIVE DESTINATION lib)
        install(FILES "include/${target}.h" DESTINATION include)
        if(NOT DEKOPHONY_BUILD_FRAMEWORK)
            # An isolated install needs the C records referenced by its public header.
            set(common "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../include")
            install(FILES "${common}/dekophony/call.h" "${common}/dekophony/error.h"
                DESTINATION include/dekophony)
            set(headers ${ARGN})
            if(NOT headers)
                set(headers dekophony_object_audio.h)
            endif()
            foreach(header IN LISTS headers)
                install(FILES "${common}/${header}" DESTINATION include)
            endforeach()
        endif()
    endif()
endfunction()
