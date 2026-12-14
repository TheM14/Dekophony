# Keep the same floating-point policy and runtime for the DLL, both standalone
# libraries and their test programs. ISA flags stay on individual SIMD sources.
function(joc_native_settings target)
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

function(joc_component target)
    joc_native_settings(${target})
    target_include_directories(${target}
        PUBLIC "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../include"
        PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src")
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE YES
        CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
endfunction()
