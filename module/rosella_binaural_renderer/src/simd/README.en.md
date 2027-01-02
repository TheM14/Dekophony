# SIMD and runtime dispatch

[中文](README.md) · [Rosella](../../README.en.md) · [Back to README](../../../../README.en.md)

The Rosella Public filterbank uses dispatched QMF analysis, synthesis and low-band hybrid kernels. Room convolution uses FFT and complex multiplication. Each kernel selects a supported instruction set at runtime while preserving byte-identical output.

```text
DEKOPHONY_SIMD=auto|scalar|sse2|avx2|avx512|neon      select automatically or set an ISA ceiling
DEKOPHONY_SIMD_LOG=1                                  report the instruction set used by each kernel
```

## Instruction sets by translation unit

MSVC sets `/arch` per translation unit and has no per-function equivalent of
`__attribute__((target("avx2")))`. Rosella compiles the kernels for each
instruction set architecture (ISA) separately. AVX2 and AVX-512 use
`/arch:AVX2` and `/arch:AVX512` on MSVC, or `-mavx2` and `-mavx512f` on GCC and Clang.
`dispatch.cpp` populates the function table at runtime. The dispatcher, CPU probe
and scalar reference omit `/arch` and use the SSE2 baseline on x86-64.

Earlier builds applied `DEKOPHONY_ENABLE_AVX2` globally, introducing AVX2 instructions
into baseline code for older processors. The option now controls only whether the
AVX2 kernels are compiled.

The private `rosella_simd` target supplies kernels for Rosella's FFT, filterbanks and room convolution. Other components can choose their own implementations independently.

As in FLAC’s `src/libFLAC/`, the filenames identify the ISA. See [simd.h](simd.h) for the kernel table and source layout, and [CMakeLists.txt](CMakeLists.txt) for per-file compiler flags.

## Build and numerical requirements

1. **Set compiler flags per file.** `CMakeLists.txt` uses `set_source_files_properties`
   to enable extended instruction sets only for the corresponding `kernels_intrin_*.cpp`
   files. Other translation units retain the baseline instruction set.
2. **Prohibit dynamic initialization in ISA-specific units.** These units share a binary
   with the baseline code. A global constructor could execute an extended instruction
   before the dispatcher checks the CPU. Constant tables can reside in `.rdata`.
3. **Preserve the scalar order of operations.** SIMD lanes may compute only independent
   outputs in parallel. Each output must retain the rounding and summation order of
   `kernels_scalar.cpp`. Keep multiplication and addition separate and disable FMA
   contraction. Layout changes may reorder stored doubles, as in rank-minor basis
   tables, term-ordered tap tables, stage-contiguous twiddle tables and band-major
   ROOM planes.

## Runtime selection

The [dispatcher](dispatch.cpp) reads `DEKOPHONY_SIMD` on first use. Automatic selection checks `avx512 → avx2 → sse2 → neon → scalar` against the build and the host. A supported explicit choice sets a ceiling. Each kernel can fall back to a lower tier. Unknown, uncompiled or unavailable settings produce a diagnostic and select automatic dispatch. Start a new process to change settings.

The [platform probe](cpu_probe.cpp) checks CPU and OS support on x86. Linux AArch64 checks ASIMD with `getauxval(AT_HWCAP)`. Other AArch64 builds assume it is available. On x86-64 the `sse2` tier returns the reference function table from `kernels_scalar.cpp`. A dispatch log identifies the tier even when it shares that implementation.

On AVX-512, `qmf_synthesis_basis` processes eight input rows and 16 outputs at a time, accumulating all 128 taps in order for each output. It handles remaining rows individually. The synthesis table follows the active kernel's layout, with 16 weights per group on AVX-512 and four on other tiers.

## Historical measurements

30-second reference cases, one binary with only `DEKOPHONY_SIMD` switched (DSP stage,
`t_render_dsp`):

| Case | `scalar` | `auto` | DSP speed-up | End-to-end wall clock |
|---|---|---|---|---|
| Binaural Rosella | 1.256 s | **0.640 s** | **1.96×** | 1.690 → **0.941 s** |
| Speaker 5.1 / 9.1.6 / ADM | — | — | 1.00× | no regression (these kernels are not on those paths) |

The original measurements showed speedups of 5.89× for the synthesis basis, 4.50× for the 13-tap low join and 2.24× for the 128-point FFT. End-to-end times also include parameter setup, copies and file I/O.

## Verifying a change

```powershell
$env:DEKOPHONY_SIMD_LOG='1'
$env:DEKOPHONY_SIMD='scalar'
ctest --test-dir build -C Release -R rosella -V
$env:DEKOPHONY_SIMD='auto'
ctest --test-dir build -C Release -R rosella -V
```

## Adding support for an instruction set

1. Implement the supported kernels in `kernels_intrin_<isa>.cpp`. Leave the remaining
   pointers as `nullptr` for per-kernel fallback.
2. In `CMakeLists.txt`, add the file to `DEKOPHONY_SIMD_SOURCES` and set
   `DEKOPHONY_SIMD_HAVE_<ISA>=1` and the compiler flag. Update `Isa`, `isa_rank`,
   `isa_compiled`, `isa_supported` and the `DEKOPHONY_SIMD` name table in `simd.h`
   and `dispatch.cpp`.
3. Verify that the kernel digests match the scalar reference byte for byte and that
   the reference renders retain their SHA-256 hashes at every tier.
