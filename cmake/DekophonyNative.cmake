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

function(dekophony_use_utf8_paths target)
    dekophony_use_shared_object(${target} dekophony_fs_utf8 core/foundation/fs_utf8.cpp)
    if(WIN32)
        target_link_libraries(${target} PRIVATE shell32)
    endif()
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
