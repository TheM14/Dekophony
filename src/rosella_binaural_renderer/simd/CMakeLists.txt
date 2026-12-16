# The DSP kernels are dispatched at run time (see simd.h): the
# baseline units stay on the ISA every x86-64 CPU has, and these two options
# decide whether the wider units are linked in at all.  Both are on by default.
# The instruction set actually executed is chosen from CPUID/XGETBV (or the
# AArch64 baseline) when the library is first used, so a binary carrying the
# AVX-512 unit still runs on a CPU without it, and JOC_SIMD=scalar|sse2|avx2|
# avx512|neon pins one tier for verification.
option(JOC_ENABLE_AVX2 "Build the runtime-dispatched AVX2 kernels" ON)
option(JOC_ENABLE_AVX512 "Build the runtime-dispatched AVX-512 kernels" ON)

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
# The x86-64 baseline is SSE2 and there is no SSE2 unit on purpose: a 128-bit
# SSE2 register is the register a scalar double already occupies, so SSE2 cannot
# widen double-precision arithmetic and hand-written SSE2 would only add moves.
# 32-bit x86 does take the AVX2 unit: AVX2 is not an x86-64-only ISA, and it is
# the only vector path such a build can have.
# AArch64 needs no probe either; ASIMD is architectural, and the NEON unit is
# how a vector path gets selected there.
# ---------------------------------------------------------------------------
set(JOC_SIMD_SOURCES
    cpu_probe.cpp
    dispatch.cpp
    kernels_scalar.cpp
)
set(JOC_SIMD_DEFINES "")

set(JOC_ARCH "")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|X86_64|EM64T)$")
        set(JOC_ARCH x86_64)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64|AARCH64)$")
        set(JOC_ARCH aarch64)
    endif()
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86|X86|IA32)$")
        set(JOC_ARCH x86_32)
    endif()
endif()
if(NOT JOC_ARCH AND DEFINED CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        set(JOC_ARCH x86_64)
    elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
        set(JOC_ARCH aarch64)
    elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "X86")
        set(JOC_ARCH x86_32)
    endif()
endif()

if(JOC_ARCH STREQUAL "x86_64")
    list(APPEND JOC_SIMD_DEFINES JOC_SIMD_HAVE_SSE2=1)
    if(JOC_ENABLE_AVX2)
        list(APPEND JOC_SIMD_SOURCES kernels_intrin_avx2.cpp)
        list(APPEND JOC_SIMD_DEFINES JOC_SIMD_HAVE_AVX2=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        else()
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx2")
        endif()
    endif()
    if(JOC_ENABLE_AVX512)
        list(APPEND JOC_SIMD_SOURCES kernels_intrin_avx512.cpp)
        list(APPEND JOC_SIMD_DEFINES JOC_SIMD_HAVE_AVX512=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx512.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
        else()
            set_source_files_properties(kernels_intrin_avx512.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx512f")
        endif()
    endif()
elseif(JOC_ARCH STREQUAL "x86_32")
    # AVX2 only: 32-bit mode addresses ZMM0-7, so the AVX-512 unit is not a fit.
    if(JOC_ENABLE_AVX2)
        list(APPEND JOC_SIMD_SOURCES kernels_intrin_avx2.cpp)
        list(APPEND JOC_SIMD_DEFINES JOC_SIMD_HAVE_AVX2=1)
        if(MSVC)
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        else()
            set_source_files_properties(kernels_intrin_avx2.cpp
                PROPERTIES COMPILE_OPTIONS "-mavx2")
        endif()
    endif()
elseif(JOC_ARCH STREQUAL "aarch64")
    list(APPEND JOC_SIMD_DEFINES JOC_SIMD_HAVE_NEON=1)
    list(APPEND JOC_SIMD_SOURCES kernels_intrin_neon.cpp)
endif()

add_library(rosella_simd OBJECT ${JOC_SIMD_SOURCES})
joc_component(rosella_simd)
target_compile_definitions(rosella_simd PRIVATE ${JOC_SIMD_DEFINES})
