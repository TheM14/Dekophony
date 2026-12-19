# Python runtime tables

[中文](README.md)

This directory contains static production tables. It does not contain user HRTFs.

`tables.npz` contains the JOC core decoding tables:

```text
analysis_window                         float64[10,64]
qmf5_window                             float64[640]
joc_huff_code_coarse_generic            int64[95,2]
joc_huff_code_fine_generic              int64[191,2]
joc_huff_code_coarse_coeff_sparse       int64[95,2]
joc_huff_code_fine_coeff_sparse         int64[191,2]
joc_huff_code_5ch_pos_index_sparse      int64[4,2]
joc_huff_code_7ch_pos_index_sparse      int64[6,2]
```

`src/joc_qmf.py` loads the QMF tables, while `src/joc_decode.py` loads the JOC Huffman trees.

## ISF coefficient data

`oamd/metadata_params.json` provides the ISF compressed base coefficients and
layout descriptors as lookup data. Gain, size, priority, position, divergence,
delta and refinement values are computed in code from formulas or fixed
constants; the size spread kernel is generated at runtime from the
`speaker_layouts` region geometry with grouped equal-power panning, an S448
weight and a power sum (20/20/8 virtual points, 20 size nodes, 35/4 position
nodes). Bed labels, routing and reference positions are derived from
`speaker_layouts` as well.

`src/oamd_params.py` parses the data file lazily and `src/oamd_math.py`
computes coefficients in a fixed float32 order; `src/speaker_renderer.py`
applies them to the object target coefficients.

## Binaural rendering tables

`rosella_kernels.npz` contains the fixed 64-QMF/77-hybrid tables used by
`.jochrtf` rendering and the personalized path’s Public filterbank (bank 1).

```text
format_version                  little-endian int32[1]
qmf_analysis_coefficients       float32[64,10]
hybrid_analysis_low_kernel      float32[3,2,13,16,2]
hybrid_synthesis_indices        int16[154,4]
hybrid_synthesis_values         float32[154]
qmf_synthesis_basis             float64[64,4,128]
qmf_synthesis_taps              float64[64,10,4]
```

**Archive provenance.** The v1 coefficients come from early measurements of the `spatialaudio.dll` filterbank responses. See the [source notes](../THIRD_PARTY_NOTICES.md#rosella-public-滤波器组). Loading promotes `float32` values to `float64`. `src/public_filterbank.py` checks the archive and each array by SHA-256. The hashes, version and 77 reference band centers contribute to the `.jochrtf` cache key.

**Independent reconstruction.** Run [`tools/generate_rosella_kernels.py`](../tools/generate_rosella_kernels.py) at the root of `python-reference`.

```sh
python tools/generate_rosella_kernels.py --public --fetch --check
```

`--public` builds all seven members from published FFmpeg n7.1 and FDK AAC v2.0.3 prototypes. `--fetch` retrieves missing sources. The script checks the inputs against pinned SHA-256 hashes. Only `--check` reads the original archive in this command. Replace `--check` with `-o public.npz` to write a new file independently.

**QMF analysis and synthesis.** Undo the sign changes at indices 384 and 512 of `sbr_qmf_window_us` to obtain the 640-sample window $c$. The script constructs the analysis coefficients $a$ and the 10-tap synthesis kernel $G$ for $p,k=0,\ldots,63$ and $\ell=0,\ldots,9$.

$$
\begin{aligned}
a_{p,\ell}&=\frac{(-1)^\ell}{128}c_{63-p+64\ell},\\
G_{k,\ell,p}&=-256\,a_{63-p,\ell}\exp\left(j\frac{\pi(k+1/2)}{128}\left[128(\ell\bmod 2)-2p-1\right]\right).
\end{aligned}
$$

Interleaving real and imaginary components gives the scaled adjoint $X_0=256 M^\top P$. The real matrix $M$ stacks the modulated analysis responses by slot lag. The target $P$ represents a 577-sample delay, and the cascade satisfies $M X_0 \approx P$. The script rounds the kernel to `float32`, then uses a `float64` SVD to retain four terms per $10\times128$ output-phase matrix. Total latency is $577+6\times64=961$ samples.

**Hybrid analysis and recombination.** The 13-tap prototypes in [ETSI TS 126 405, section 5.2.2, Table 1](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf#page=8) split the three lowest QMF bands into $8+4+4$ children. For $Q\in\lbrace8,4\rbrace$, round the half-bin pre-rotation to `float32` before applying integer-bin modulation. In v1 band order, synthesis conjugates negative-frequency children before summing each group $C_p$ and maps the high bands directly.

$$
\begin{aligned}
H_q[n]&=g_Q[n]\exp\left(j\frac{2\pi}{Q}(q+\tfrac{1}{2})(n-6)\right),\quad n=0,\ldots,12,\\
Y_p&=\sum_{q\in C_p}(\Re X_q+j\,s_q\Im X_q),\quad s_q\in\lbrace-1,1\rbrace,\quad p=0,1,2,\\
Y_{3+b}&=X_{16+b},\quad b=0,\ldots,60.
\end{aligned}
$$

**Comparison with v1.** The contents of `format_version` and the three `hybrid_*` arrays match byte for byte. The maximum absolute errors are about `4.66e-10` for the QMF analysis coefficients and `2.39e-7` for the synthesis matrix `taps @ basis`. The check compares the product because singular vectors can change sign. The individual factors and the NPZ file are not guaranteed to match byte for byte.

### 11-tap Rosella filterbank

`rosella_captured_kernels.npz` holds the bank selected by `--rosella-filterbank 2`:

```text
format_version                  little-endian int32[1]
qmf_prototype                   float32[64,10]
rotation                        complex64[64]
hybrid                          complex64[22]
```

The table values are promoted to float64/complex128 on load. The full
analysis/synthesis latency is 448 samples (961 for the public bank). This file
contains no personalized HRTF or room tuning.

Public availability of a standard does not by itself grant permission to
practice related patent claims.

SOFA is the user-visible source of truth. A `.jochrtf` file is a disposable JOC
compiled HRTF cache that can be rebuilt from SOFA. The cache contains
transformed source-HRTF data and remains subject to the source SOFA/HRTF
dataset's licence and redistribution restrictions.
