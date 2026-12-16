# The DSP kernels are dispatched at run time (see simd.h): the
# baseline units stay on the ISA every x86-64 CPU has, and these two options
# decide whether the wider units are linked in at all.  Both are on by default.
# The instruction set actually executed is chosen from CPUID/XGETBV (or the
# AArch64 baseline) when the library is first used, so a binary carrying the
# AVX-512 unit still runs on a CPU without it, and DEKOPHONY_SIMD=scalar|sse2|avx2|
# avx512|neon pins one tier for verification.
option(DEKOPHONY_ENABLE_AVX2 "Build the runtime-dispatched AVX2 kernels" ON)
option(DEKOPHONY_ENABLE_AVX512 "Build the runtime-dispatched AVX-512 kernels" ON)

# ---------------------------------------------------------------------------
# Runtime-dispatched SIMD kernels (simd.h explains the contract).
#
# One flat directory, the ISA in the file name (`kernels_intrin_<isa>.cpp`),
# never in a subdirectory.  MSVC has no function-level ISA attribute, so every
# ISA lives in its own translation unit compiled with its own flag, and
# dispatch.cpp -- built for the baseline ISA -- picks one when the library is
# first used.  Only a `kernels_intrin_*.cpp` unit ever gets a wider flag, so a
# baseline unit cannot inherit one by accident.
#
# x86-64 exposes the SSE2 baseline through the scalar kernel table.
# AVX2 can also be built on 32-bit x86. AArch64 builds include the NEON unit.
# See cpu_probe.cpp for platform checks and dispatch.cpp for per-kernel fallback.
# ---------------------------------------------------------------------------
set(DEKOPHONY_SIMD_SOURCES
    cpu_probe.cpp
    dispatch.cpp
    kernels_scalar.cpp
)
set(DEKOPHONY_SIMD_DEFINES "")

set(DEKOPHONY_ARCH "")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|X86_64|EM64T)$")
        set(DEKOPHONY_ARCH x86_64)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64|AARCH64)$")
        set(DEKOPHONY_ARCH aarch64)
    endif()
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86|IA32)$")
        set(DEKOPHONY_ARCH x86_32)
    endif()
endif()
if(NOT DEKOPHONY_ARCH AND DEFINED CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        set(DEKOPHONY_ARCH x86_64)
    elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
        set(DEKOPHONY_ARCH aarch64)
    elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
        set(DEKOPHONY_ARCH x86_32)
    endif()
endif()

if(DEKOPHONY_ARCH STREQUAL "x86_64")
    list(APPEND DEKOPHONY_SIMD_DEFINES DEKOPHONY_SIMD_HAVE_SSE2=1)
    if(DEKOPHONY_ENABLE_AVX2)
        list(APPEND DEKOPHONY_SIMD_SOURCES kernels_intrin_avx2.cpp)
        list(APPEND DEKOPHONY_SIMD_DEFINES DEKOPHONY_SIMD_HAVE_AVX2=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        else()
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx2")
        endif()
    endif()
    if(DEKOPHONY_ENABLE_AVX512)
        list(APPEND DEKOPHONY_SIMD_SOURCES kernels_intrin_avx512.cpp)
        list(APPEND DEKOPHONY_SIMD_DEFINES DEKOPHONY_SIMD_HAVE_AVX512=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx512.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
        else()
            set_source_files_properties(kernels_intrin_avx512.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx512f")
        endif()
    endif()
elseif(DEKOPHONY_ARCH STREQUAL "x86_32")
    # AVX2 only: 32-bit mode addresses ZMM0-7, so the AVX-512 unit is not a fit.
    if(DEKOPHONY_ENABLE_AVX2)
        list(APPEND DEKOPHONY_SIMD_SOURCES kernels_intrin_avx2.cpp)
        list(APPEND DEKOPHONY_SIMD_DEFINES DEKOPHONY_SIMD_HAVE_AVX2=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        else()
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx2")
        endif()
    endif()
elseif(DEKOPHONY_ARCH STREQUAL "aarch64")
    list(APPEND DEKOPHONY_SIMD_DEFINES DEKOPHONY_SIMD_HAVE_NEON=1)
    list(APPEND DEKOPHONY_SIMD_SOURCES kernels_intrin_neon.cpp)
endif()

add_library(rosella_simd OBJECT ${DEKOPHONY_SIMD_SOURCES})
dekophony_component(rosella_simd)
target_compile_definitions(rosella_simd PRIVATE ${DEKOPHONY_SIMD_DEFINES})
