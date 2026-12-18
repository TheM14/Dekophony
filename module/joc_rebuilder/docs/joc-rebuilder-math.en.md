# Mathematical Model of E-AC-3 JOC Object Reconstruction

[中文](joc-rebuilder-math.md) · [Module README](../README.en.md) · [Rebuilder interface](../README.en.md#inputs-and-outputs) · [Decoder interface](../../eac3_decoder/README.en.md#pcm-frame-format-and-channel-order) · [Object audio model](../../../docs/object-audio.en.md)

E-AC-3 Joint Object Coding (JOC) mixes multiple audio objects into a backwards-compatible multichannel downmix while transmitting time- and frequency-varying reconstruction parameters alongside object metadata. Because one downmix channel may carry several objects and one object may span multiple channels, **object reconstruction** decomposes the decoded carrier waveforms into complex frequency subbands, forms real-weighted linear combinations across carriers at every time-frequency bin, synthesizes each object back to time-domain PCM, and pairs the waveforms with spatial metadata for downstream renderers. Because linear recombination operates on fewer carriers than objects, it generally cannot invert the mix uniquely to recover independent pre-mix stems.

Section 1 defines bitstream units and time-frequency grids; Section 2 summarizes the system model and matrices; Sections 3–9 derive the complete normal-frame signal path; Section 10 specifies the cross-frame recovery state machine; Section 11 couples waveforms to OAMD metadata timelines; and Section 12 summarizes specification departures, verification methods, and scope boundaries. Where the printed standard and the current codebase differ, calculations follow the implementation and differences are cataloged in Section 12.1.

---

## 1. Bitstream Fundamentals and Time Base

This section follows [ETSI TS 102 366 V1.4.1](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf) (E-AC-3 core bitstream) and [ETSI TS 103 420 V1.2.1](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf) (object audio extension).

### 1.1 Samples, Audio Blocks, Syncframes, and Substreams

PCM samples audio uniformly at rate $F_s$ (Hz). All sample counts and durations below are **per channel**; channels advance in parallel by one sample period $1/F_s$ per instant.

| Time unit | Definition | Duration |
|---|---|---|
| PCM sample | One real amplitude sample on one channel | $1 / F_s\thinspace\mathrm{s}$ |
| Audio block | Core E-AC-3 coding unit advancing 256 samples per channel | $256 / F_s\thinspace\mathrm{s}$ |
| Syncframe | Compressed unit with sync header in one substream containing $B$ blocks | $256 B / F_s\thinspace\mathrm{s}$ |
| Six-block codec frame | Object metadata clock step of $6 \times 256 = 1536$ samples per channel | $1536 / F_s\thinspace\mathrm{s}$ |

In E-AC-3, the 2-bit `numblkscod` field specifies $B$ blocks per syncframe and the 11-bit `frmsiz` field $u$ specifies syncframe length $2(u + 1)$ bytes ([TS 102 366, E.1.3.1.3–E.1.3.1.5, Tables E.1.2–E.1.3](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=127); [F.2](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=193)):

| `numblkscod` | $B$ | Samples per channel ($256B$) | Duration at 48 kHz (ms) |
|---|---:|---:|---:|
| `00` | 1 | 256 | $5.333\ldots$ |
| `01` | 2 | 512 | $10.666\ldots$ |
| `10` | 3 | 768 | $16$ |
| `11` | 6 | 1536 | $32$ |

An independent substream carries the base programme while associated dependent substreams add extension channels over the **same** time interval: one 6-block independent syncframe plus one 6-block dependent syncframe still advances time by 1536 samples. [TS 103 420, 5.3.2, Fig. 5](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=25) advances the metadata clock by 1536 samples per codec frame, and [CMAF profile E.3](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=82) likewise mandates 6 blocks per syncframe.

### 1.2 Carrier Channels, Objects, and Dual EMDF Payloads

Full-band downmix channels entering matrix reconstruction are called **carriers** (count $C$); the independent low-frequency effects (LFE) channel bypasses the matrix and is excluded from $C$. EMDF carries two complementary payloads in the last dependent substream when present, linked by matching `groupid` ([TS 103 420, 8.1–8.2, Tables 55–56](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=68)):

| EMDF payload | Role | Principal fields |
|---|---|---|
| ID14, JOC (Joint Object Coding) | Linear carrier-to-object mapping | Downmix config, object count, `clipgain`, sequence counter, per-object parameter bands & matrix coefficients |
| ID11, OAMD (Object Audio Metadata) | Object identity and spatial attributes | Programme declarations (Bed/ISF/dynamic), 3D coordinates, size, gain, and event scheduling |

The 3-bit ID14 field `joc_dmx_config_idx`, denoted $k \in \lbrace 0, 1, 2, 3, 4 \rbrace$, determines carrier count and surround phase-shift flag ([TS 103 420, Tables 47–48](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=57)):

| $k$ | Base five channels | Extra pair | $C$ | Surround $90^\circ$ phase-shift flag |
|---:|---|---|---:|---|
| 0 | L, R, C, Ls, Rs | None | 5 | No |
| 1 | L, R, C, Ls, Rs | Lb, Rb | 7 | No |
| 2 | L, R, C, Ls, Rs | Tfl, Tfr | 7 | No |
| 3 | L, R, C, Ls, Rs | None | 5 | Yes |
| 4 | L, R, C, Ls, Rs | Tfl, Tfr | 7 | Yes |

`joc_num_objects_bits` plus 1 gives the declared object count. Each present object independently chooses frequency resolution, time resolution, coding mode (dense or sparse), and quantization precision ([TS 103 420, 6.2–6.3](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=55)).

### 1.3 Subbands, Timeslots, Parameter Bands, and Data Points

JOC employs a 64-channel complex quadrature mirror filterbank (QMF; [TS 103 420, 6.4](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=60), [7.1–7.4](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=65)) decomposing each real carrier into a 2D complex array:

- **Subband**: 64 frequency rows ($b = 0, \ldots, 63$) uniformly spanning $[0, F_s/2]$.
- **Timeslot**: time column advancing by 64 new PCM samples per column.

| Time-frequency quantity | Per audio block (256 samples) | Per 6-block codec frame (1536 samples) |
|---|---:|---:|
| New real PCM samples per channel | 256 | 1536 |
| QMF timeslots | $256 / 64 = 4$ | $1536 / 64 = 24$ |
| New complex samples per subband | 4 | 24 |
| Total complex samples across 64 subbands | $64 \times 4$ | $64 \times 24$ |

To compress metadata bitrate, ID14 groups adjacent subbands into **parameter bands** ($P \in \lbrace 1, 3, 5, 7, 9, 12, 15, 23 \rbrace$) and specifies **data points** ($D \in \lbrace 1, 2 \rbrace$) per frame ([TS 103 420, Tables 50–52](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=58), [6.3.4.3](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=59), [Table 54](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=61)), expanding and interpolating back to the $64 \times 24$ grid during decoding.

---

## 2. System Model and Processing Flow

### 2.1 I/O Contract, Global Indices, and Channel Mapping

The rebuilder operates at fixed $F_s = 48000\thinspace\mathrm{Hz}$ with 1536-sample (32 ms) aligned [`CorePcmFrame`](../../eac3_decoder/README.en.md#pcm-frame-format-and-channel-order) inputs (audio block $\approx 5.333\thinspace\mathrm{ms}$, QMF slot $\approx 1.333\thinspace\mathrm{ms}$). For frame $f \in \mathbb{Z}_{\ge 0}$, intra-frame slot $t \in \lbrace 0, \ldots, 23 \rbrace$, and intra-slot sample $r \in \lbrace 0, \ldots, 63 \rbrace$, define intra-frame sample $m$, global slot $s$, and global sample $n$:

$$
m = 64t + r, \qquad
s = 24f + t, \qquad
n = 1536f + m = 64s + r,
$$

with frame timestamp `pts_samples` $= 1536f$. Pre-stream samples and histories ($n < 0$ or $s < 0$) are zero. Input interleaved `float32` PCM maps to carrier waveforms $x_c[n]$ ($c = 0, \ldots, C - 1$) and $x_{\mathrm{LFE}}[n]$ as follows:

| Input layout | Internal carrier order ($c = 0, \ldots, C - 1$) | Interleaved PCM indices | LFE index |
|---|---|---|---:|
| 5.1 | L, R, C, Ls, Rs | 0, 1, 2, 4, 5 | 3 |
| 7.1 (rear surrounds) | L, R, C, Ls, Rs, Lb, Rb | 0, 1, 2, 6, 7, 4, 5 | 3 |
| 5.1.2 (height/top pair) | L, R, C, Ls, Rs, extra L, extra R | 0, 1, 2, 4, 5, 6, 7 | 3 |

### 2.2 Single-Frame Signal Processing Flow

![Four signal paths and gain placement in a normal frame](figures/joc-signal-flow.en.svg)

| Step | Section | Operation | Frame output |
|---:|---|---|---|
| 1 | §3, §10 | Select valid parameters via sequence state machine; apply `clipgain` ramp $G[n]$ to all carriers and LFE | $C + 1$ real buffers of 1536 samples ($u_c[n], u_{\mathrm{LFE}}[n]$) |
| 2 | §3.4, §4 | Delay L, R, C, and extra pair by 640 samples then QMF-analyze; QMF-analyze Ls, Rs directly | One $64 \times 24$ complex matrix $\mathbf{X}_c^{(f)}$ per carrier |
| 3 | §5 | Align Ls, Rs by 10 slots in subband domain with $k$-controlled phase compensation | Aligned carrier vector $\widehat{\mathbf{x}}_{b,s} \in \mathbb{C}^C$ |
| 4 | §6, §7.1–7.2 | Huffman-decode ID14, reverse modular differences, dequantize, expand bands, interpolate in time | Real matrix $\mathbf{M}_{b,s} \in \mathbb{R}^{15 \times C}$ per $(b, s)$ |
| 5 | §7.3 | Compute $\mathbf{z}_ {b,s} = \mathbf{M}_ {b,s} \widehat{\mathbf{x}}_{b,s}$ at every $(b, s)$ | One $64 \times 24$ complex matrix $\mathbf{Z}_o^{(f)}$ per object slot |
| 6 | §8, §9.1 | Synthesize 15 object slots via 10-slot overlap-add QMF; delay independent LFE by 1217 samples | 16 real buffers of 1536 samples |
| 7 | §9.2, §11 | Clamp each plane to $[-1, 1]$, scale by user gain $S$, round to `float32`, attach ID11 scene | `ObjectAudioFrame` (plane 0 = LFE, planes 1–15 = objects) |

The interface reserves 15 persistent full-band object slots ($o = 0, \ldots, 14$); absent objects keep their slot indices.

### 2.3 Core Matrices and Notation

For carrier $c$ and frame $f$, the QMF data matrix $\mathbf{X}_ c^{(f)} \in \mathbb{C}^{64 \times 24}$ has entries $[\mathbf{X}_ c^{(f)}]_ {b,t} = X_{c,b,24f+t}$ ($0 \le b < 64$, $0 \le t < 24$), and analogously for $\mathbf{Z}_ o^{(f)} \in \mathbb{C}^{64 \times 24}$. Four core operators govern the pipeline:

| Matrix | Dimension & field | Rows | Columns | Role |
|---|---|---|---|---|
| $\mathbf{X}_c^{(f)}, \mathbf{Z}_o^{(f)}$ | $64 \times 24$, $\mathbb{C}$ | Subband $b$ | Frame slot $t$ | Complex subband sequence for one carrier or object frame |
| $\mathbf{A}$ | $64 \times 640$, $\mathbb{C}$ | Subband $b$ | Window lag $\ell$ | Analysis QMF mapping 640 overlapping samples to 64 complex subbands |
| $\mathbf{M}_{b,s}$ | $15 \times C$, $\mathbb{R}$ | Object slot $o$ | Carrier $c$ | Real carrier-to-object reconstruction matrix at $(b, s)$ |
| $\mathbf{B}_i$ | $64 \times 128$, $\mathbb{R}$ | Intra-slot $r$ | 64 real + 64 imag | Synthesis QMF mapping lookback slot $i$ ($0 \le i \le 9$) to 64 time samples |

---

## 3. Input Gain (`clipgain`) and Pre-Analysis Alignment

### 3.1 `clipgain` Encoding and Specification Departure

ID14 supplies a per-frame linear amplitude target `clipgain` applied identically to all carriers and LFE (non-linear clipping occurs later at output in Section 9.2). With 3-bit `joc_clipgain_x_bits` $x_{\mathrm{cg}} \in \lbrace 0, \ldots, 7 \rbrace$ and 5-bit `joc_clipgain_y_bits` $y_{\mathrm{cg}} \in \lbrace 0, \ldots, 31 \rbrace$, the printed formula in [TS 103 420 V1.2.1, 6.3.3.2, p. 58](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=58) differs from the [parser](../src/bitstream/joc_parser.cpp):

| Source | Formula | $(4, 16)$ | $(5, 16)$ | Range |
|---|---|---:|---:|---|
| Printed specification | $1 + \dfrac{y_{\mathrm{cg}}}{32}\thinspace 2^{x_{\mathrm{cg}}-4}$ | 1.5 | 2 | $[1, 8.75]$ |
| Implementation | $2^{x_{\mathrm{cg}}-4}\left(1 + \dfrac{y_{\mathrm{cg}}}{32}\right)$ | 1.5 | 3 | $[0.0625, 15.75]$ |

The two expressions differ by $2^{x_{\mathrm{cg}}-4} - 1$ and coincide only at $x_{\mathrm{cg}} = 4$. All subsequent equations use the implementation formula.

### 3.2 Inter-Frame Ramp and Sample-Wise Application

Let $g_f$ denote frame $f$'s active gain target (preserved across hold frames). Over the first audio block (256 samples), gain ramps linearly from $g_{f-1}$ at $m = 0$ to $g_f$ at $m = 256$:

$$
G[1536f + m] =
\begin{cases}
g_{f-1} + \dfrac{m}{256}(g_f - g_{f-1}), & 0 \le m < 256,\\
g_f, & 256 \le m < 1536.
\end{cases}
$$

On the first valid frame immediately after reset, $g_{-1} = g_0$ (no ramp). If one or more initial passthrough frames precede the first valid frame, analysis and LFE delay lines advance at gain 1, so the first valid frame ramps from 1 to $g_f$ (e.g., for $1 \to 2$, samples $m = 0, 128, 255, 256$ receive $1, 1.5, 1.99609375, 2$; an LFE sample of 0.25 at $m = 128$ yields 0.5 on immediate start vs. 0.375 after passthrough).

$$
\boxed{
u_c[n] = G[n]\thinspace x_c[n], \qquad
u_{\mathrm{LFE}}[n] = G[n]\thinspace x_{\mathrm{LFE}}[n].
}
$$

Every target produced by the implementation formula is an integer multiple of $1/512$ and exact in `float32`. Carrier products $u_c[n]$ round to `float32` before entering delay lines and double-precision QMF analysis; $u_{\mathrm{LFE}}[n]$ enters its delay line in double precision. In the legacy low-level entry `ejoc_renderer_process` ([`eac3joc_core.h`](../../../include/eac3joc_core.h)), an extra linear multiplier `phase_new` scales the carrier target (`phase_new × clipgain`) while LFE still uses `clipgain` (identical when `phase_new = 1`).

### 3.3 Non-Commutativity with Delay and Analysis Windows

Denoting an $L$-sample delay by $(\mathcal{D}_ L x)[n] = x[n - L]$, time-varying gain $G[n]$ satisfies $(\mathcal{D}_ L(Gx))[n] = G[n - L] x[n - L] \ne G[n](\mathcal{D}_ L x)[n]$: applying gain after delay would overwrite historical samples with the current frame's gain. Likewise, for analysis row coefficients $a_\ell$ ($0 \le \ell < 640$) ending at sample $N$, multiplying before versus after analysis differs by $\sum_{\ell=0}^{639} a_\ell(G[N - \ell] - G[N]) x[N - \ell]$, which is non-zero whenever the window straddles the 256-sample ramp.

### 3.4 Pre-Analysis Carrier Time Alignment

Surrounds Ls and Rs ($c = 3, 4$) undergo phase compensation and 10-slot alignment in the subband domain; all other carriers are delayed by 640 samples (10 slots) prior to QMF analysis:

$$
v_c[n] =
\begin{cases}
u_c[n], & c \in \lbrace 3, 4 \rbrace\quad (\mathrm{Ls, Rs}),\\
u_c[n - 640], & c \in \lbrace 0, 1, 2 \rbrace\text{ or }c \in \lbrace 5, 6 \rbrace.
\end{cases}
$$

---

## 4. Analysis QMF Filterbank

### 4.1 Complex Subband Decomposition and Frequency Grid

For real signals at $F_s = 48000\thinspace\mathrm{Hz}$, independent spectral content spans $[0, F_s/2] = [0, 24000\thinspace\mathrm{Hz}]$. Uniformly partitioning into 64 nominal subbands yields nominal bandwidth spacing $\Delta\nu = F_s / (2 \times 64) = 375\thinspace\mathrm{Hz}$. Subband $b \in \lbrace 0, \ldots, 63 \rbrace$ covers $[b\Delta\nu, (b+1)\Delta\nu)$ (band 63 includes 24 kHz) with modulation center frequency $\nu_b$ and digital angular frequency $\omega_b$:

$$
\nu_b = \left(b + \frac{1}{2}\right)\Delta\nu, \qquad
\omega_b = \frac{2\pi\nu_b}{F_s} = \frac{(2b + 1)\pi}{128}\ \mathrm{rad/sample}.
$$

| Subband $b$ | Nominal range (Hz) | Center $\nu_b$ (Hz) |
|---:|---:|---:|
| 0 | 0 – 375 | 187.5 |
| 1 | 375 – 750 | 562.5 |
| 2 | 750 – 1125 | 937.5 |
| 31 | 11625 – 12000 | 11812.5 |
| 63 | 23625 – 24000 | 23812.5 |

Each band updates once per 64 PCM samples, giving complex timeslot rate $F_{\mathrm{slot}} = F_s / 64 = 750\thinspace\mathrm{complex\ samples/s}$ (**375 Hz is the frequency-axis spacing; 750 Hz is the time-axis slot rate**). Across 64 bands, 48000 complex values/s (96000 real numbers/s) form a $2\times$ oversampled representation of $[0, 24\thinspace\mathrm{kHz}]$.

![Normalized magnitude responses of the first three QMF analysis filters](figures/joc-qmf-response.en.svg)

At the 375 Hz boundary, bands 0 and 1 both exhibit normalized magnitude $\approx 0.70749$ ($\approx -3.006\thinspace\mathrm{dB}$), demonstrating smooth transition-band overlap.

### 4.2 Windowing, Polyphase Folding, and Complex Modulation Matrix

Fix one carrier (omitting $c$) and set slot end $N_s = 64s + 63$. Form lag-ordered history $\mathbf{v}_ s \in \mathbb{R}^{640}$ with $[\mathbf{v}_ s]_ \ell = v[N_s - \ell]$ ($0 \le \ell < 640$) and prototype weights $w_\ell = \texttt{kAnalysisWindow}[639 - \ell]$ ([`qmf_tables.h`](../src/qmf_tables.h), matching reversed `prot64` from the [ETSI numerical archive](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p0.zip) element-for-element in `float32`).

1. **Windowing**: $\mathbf{W} = \operatorname{diag}(w_0, \ldots, w_{639}) \in \mathbb{R}^{640 \times 640}$.
2. **128-point polyphase folding**: $\mathbf{p}_ s = \mathbf{P}\mathbf{W}\mathbf{v}_ s \in \mathbb{R}^{128}$ with $P_{q,\ell} = \mathbf{1}_ {\lbrace \ell \bmod 128 = q \rbrace}$:

$$
p_s[q] = \sum_{a=0}^{4} w_{q + 128a}\thinspace v[N_s - q - 128a], \qquad 0 \le q < 128.
$$

3. **Complex modulation**: $\mathbf{D} \in \mathbb{C}^{64 \times 128}$ with $D_{b,q} = -e^{j(2b+1)\pi q/128}/128$. Composing $\mathbf{A} = \mathbf{D}\mathbf{P}\mathbf{W} \in \mathbb{C}^{64 \times 640}$ yields

$$
A_{b,\ell} = -\frac{w_\ell}{128}\thinspace e^{j\omega_b(\ell \bmod 128)},
$$

$$
\boxed{
[\mathbf{X}_c^{(f)}]_{b,t} = -\frac{1}{128}\sum_{\ell=0}^{639} w_\ell\thinspace e^{j(2b+1)\pi(\ell \bmod 128)/128}\thinspace v_c[1536f + 64t + 63 - \ell].
}
$$

### 4.3 Standard Modulation Reference and 64-Point FFT Equivalence

Relative to [TS 103 420, 7.2, p. 66](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=66) ($D^{\mathrm{std}}_ {b,q} = e^{j\omega_b(q - 1/2)}$), $D_{b,q} = -(e^{j\omega_b/2}/128) D^{\mathrm{std}}_ {b,q}$—a constant scale and per-band phase shift matched exactly on synthesis (Section 8).

Splitting $\mathbf{p}_s$ into $p_s[\ell]$ and $p_s[64+\ell]$ ($\ell = 0, \ldots, 63$, corresponding to `folded_odd_blocks` and `folded_even_blocks` at index $63 - \ell$ in `analyze_qmf_slot`) and using $e^{j64\omega_b} = j(-1)^b$ yields

$$
X_{b,s} = -\frac{1}{128}\sum_{\ell=0}^{63}\bigl(p_s[\ell] + j(-1)^b p_s[64 + \ell]\bigr) e^{j\omega_b\ell}.
$$

Defining pre-rotated sequence $a_s[\ell] = (-p_s[\ell] + j p_s[64 + \ell]) e^{-j\pi\ell/128}$ and its unnormalized 64-point forward DFT $\mathcal{F}_ s[h] = \sum_{\ell=0}^{63} a_s[\ell] e^{-j2\pi h\ell/64}$, conjugating $\mathcal{F}_ s[h]$ and reversing $\mathcal{F}_ s[63 - h]$ recover even and odd subbands exactly:

$$
X_{2h,s} = \frac{\overline{\mathcal{F}_s[h]}}{128}, \qquad
X_{2h+1,s} = \frac{\mathcal{F}_s[63 - h]}{128}, \qquad 0 \le h < 32.
$$

### 4.4 Frequency Response and Real-Signal Superposition

Driving subband $b$ with $v[n] = e^{j2\pi\nu n / F_s}$ yields $X_{b,s} = e^{j2\pi\nu N_s / F_s} H_b(\nu)$ where, using $e^{j\omega_b(\ell \bmod 128)} = (-1)^{\lfloor \ell / 128 \rfloor} e^{j\omega_b\ell}$,

$$
H_b(\nu) = -\frac{1}{128}\sum_{\ell=0}^{639} (-1)^{\lfloor \ell / 128 \rfloor} w_\ell\thinspace e^{-j2\pi(\nu - \nu_b)\ell / F_s}.
$$

All 64 filters are frequency-shifted copies of one prototype with center magnitude $|H_b(\nu_b)| \approx 0.70678033$ and boundary magnitude $|H_b(\nu_b \pm 187.5)| \approx 0.50004106$ (ratio $\approx 0.70749$). For a real cosine $\cos(2\pi\nu n/F_s + \phi)$ with $\psi_s = 2\pi\nu N_s/F_s + \phi$, $X_{b,s} = \tfrac{1}{2}(e^{j\psi_s} H_b(\nu) + e^{-j\psi_s} H_b(-\nu))$; near DC and Nyquist both positive- and negative-frequency terms contribute significantly.

---

## 5. Carrier Time Alignment and Surround Phase Compensation

### 5.1 Equivalence of Time-Domain and Subband-Domain Delay

Denoting row $b$ of the time-invariant analysis operator by $\mathcal{A}_ b$, $N_s - 640 = N_{s-10}$ implies $(\mathcal{A}_ b \mathcal{D}_ {640} u)[s] = (\mathcal{A}_ b u)[s - 10]$. With phase shift off, all carriers share an exact 10-slot (640-sample, $\approx 13.33\thinspace\mathrm{ms}$) reference alignment:

$$
\widehat{X}_{c,b,s} =
\begin{cases}
X_{c,b,s}, & c \notin \lbrace 3, 4 \rbrace,\\
X_{c,b,s-10}, & c \in \lbrace 3, 4 \rbrace.
\end{cases}
$$

### 5.2 Phase Compensation in Subbands 1–63

Let $\sigma = \mathbf{1}_{\lbrace k \in \lbrace 3, 4 \rbrace \rbrace}$ (locked to the first valid group in file tasks via `lock_initial_phase = true`; updated per valid group in streaming and standalone `Rebuilder`). For $c \in \lbrace 3, 4 \rbrace$ and $1 \le b < 64$,

$$
\widehat{X}_{c,b,s} = e^{-j\sigma\pi/2}\thinspace X_{c,b,s-10}, \qquad -j(I + jQ) = Q - jI.
$$

A pure delay cannot substitute for constant $-90^\circ$ rotation across frequency, and rotation must precede carrier mixing because no single post-mix scalar $h$ can satisfy $h(a + d) = a - jd$ for arbitrary front and surround contributions $a, d$.

### 5.3 21-Tap Complex FIR Filter in the Lowest Subband ($b = 0$)

Near DC, positive and negative frequencies overlap inside band 0, so a uniform $-j$ rotation cannot treat them separately. When $c \in \lbrace 3, 4 \rbrace$ and $\sigma = 1$, band 0 applies a 21-tap even-symmetric complex FIR filter $h_i = 2(b_i^{\mathrm{dc}} + j a_i^{\mathrm{dc}})$ (coefficients from Appendix A; $h_{20-i} = h_i$) directly to unaligned $X_{c,0,s}$:

$$
\boxed{
\widehat{X}_{c,0,s} = \sum_{i=0}^{20} h_i\thinspace X_{c,0,s - 20 + i}
= h_{10} X_{c,0,s-10} + \sum_{d=1}^{10} h_{10+d}\bigl(X_{c,0,s-10-d} + X_{c,0,s-10+d}\bigr).
}
$$

Its center sits at slot $s - 10$, embedding the 10-slot alignment. For $X_s = e^{j\Omega s}$ ($\Omega = 2\pi\nu / F_{\mathrm{slot}} \bmod 2\pi$, mapping $0\text{–}375\thinspace\mathrm{Hz}$ to $0\text{–}\pi$), factoring out $e^{-j10\Omega}$ gives $F_0(\Omega) = h_{10} + 2\sum_{d=1}^{10} h_{10+d}\cos(d\Omega)$:

| Subband angular frequency $\Omega$ (rad/slot) | Example frequency $\nu$ (Hz) | Delay-removed $F_0(\Omega)$ |
|---|---:|---:|
| $0$ | 0 | $1.002189 - 2.451171j$ |
| $\pi/2$ | 187.5 | $0.000762 - 1.000689j$ |
| $\pi$ | 375 | $0.000954 - 1.000355j$ |

Because $F_0(-\Omega) = F_0(\Omega)$, real-signal DC behavior must be evaluated jointly with synthesis (Appendix B). The original design objective for these 21 taps is unconfirmed. When $\sigma = 0$, band 0 takes $X_{c,0,s-10}$ while continuing to update its 20-slot history.

---

## 6. ID14 Matrix Decoding and Frequency Expansion

### 6.1 Header Fields, Huffman Decoding, and Quantization Grids

ID14 begins with 30 fixed bits (12-bit `joc_header`, 8-bit `clipgain`, 10-bit sequence counter), followed by per-object presence flags, parameter-band count $P$, dense/sparse mode, precision bit $q \in \lbrace 0, 1 \rbrace$, slope mode, and data-point count $D \in \lbrace 1, 2 \rbrace$ ([TS 103 420, 6.2](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=55)). Note that `joc_num_objects_bits` up to 15 allows 16 declared objects in the spec ([6.3.2.4](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=57)); value 14 fills all 15 slots, while value 15 triggers `DEKOPHONY_FRAME_STATUS_OBJECTS_CLAMPED` and enters Section 10 fault handling.

Huffman trees ([`joc_huffman_tables.h`](../src/bitstream/joc_huffman_tables.h)) decode frequency-differential integer symbols per precision and mode (plus $C = 5, 7$ channel-index trees for sparse mode). Define level count $N_q$, zero level $H$, and non-negative modulo $[\cdot]_N$:

$$
N_q = 96(1 + q), \qquad
H = \frac{N_q}{2} = 48(1 + q), \qquad
[x]_N = x - N\left\lfloor\frac{x}{N}\right\rfloor \in \lbrace 0, \ldots, N - 1 \rbrace.
$$

Each data point $d$ restarts independently from its initial state (omitting $(o, d)$ below).

### 6.2 Dense and Sparse Modular Differential Reconstruction

**Dense mode.** Each carrier accumulates its coded differences $\Delta_{c,p}$ independently modulo $N_q$ starting from $H$:

$$
Q_{c,-1} = H, \qquad
Q_{c,p} = [Q_{c,p-1} + \Delta_{c,p}]_{N_q} = \left[H + \sum_{i=0}^{p} \Delta_{c,i}\right]_{N_q}.
$$

**Sparse mode.** Each band specifies one active carrier index $a_p$ (3-bit absolute $I_0 \in [0, C - 1]$, then modulo $C$ increments $I_p$) and one coefficient difference $V_p$. The [parser](../src/bitstream/joc_parser.cpp) maintains a single cross-channel accumulator $\kappa_p$ (never reset on channel change) and fills inactive carriers with the zero level $H$:

$$
a_0 = I_0, \qquad a_p = [a_{p-1} + I_p]_C \quad (p > 0),
$$

$$
\kappa_{-1} = 50(1 + q), \qquad
\kappa_p = [\kappa_{p-1} + V_p]_{N_q}, \qquad
Q_{c,p} =
\begin{cases}
\kappa_p, & c = a_p,\\
H, & c \ne a_p.
\end{cases}
$$

> [!NOTE]
> **Departure from printed pseudocode:** [TS 103 420, 6.6.2, Pseudocode 2](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=62) adds adjacent channel symbols, fills inactive entries with $50(1+q)$, and indexes the same carrier's previous band; this implementation accumulates $a_p$, fills inactive entries with $H = 48(1+q)$, and carries $\kappa_{p-1}$ across channel changes.

### 6.3 Dequantization and Sparse Worked Example

Following [TS 103 420, 6.6.4, Pseudocode 5](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=63),

$$
T_{o,d,c,p} = (Q_{o,d,c,p} - H)\thinspace\frac{820}{4096(1 + q)},
$$

with step $0.2001953125$ (coarse) or $0.10009765625$ (fine). Note the crucial distinction between the **sparse initial grid point** $50(1+q)$ (50 coarse / 100 fine, corresponding to $1640/4096$) and the **zero-weight grid point** $H = 48(1+q)$ (48 coarse / 96 fine): filling inactive entries with 50 in coarse mode would inject a spurious weight of $(50 - 48) \times 820 / 4096 = 0.400390625$ on every inactive carrier.

**Worked example.** For $C = 5$, coarse ($q = 0$), $P = 3$, $I = (4, 2, 0)$, and $V = (1, 1, 95)$:

| $p$ | Active carrier $a_p$ | $\kappa_p$ | Active weight $T$ | Four inactive weights |
|---:|---|---:|---:|---:|
| 0 | 4 (Rs) | 51 | $0.6005859375$ | 0 |
| 1 | 1 (R, $[4+2]_5$) | 52 | $0.80078125$ | 0 |
| 2 | 1 (R) | 51 | $0.6005859375$ | 0 |

### 6.4 Complete Parameter-Band to QMF-Subband Mapping

All eight partitions of [TS 103 420, Table 54](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=61) listed by start subband $B_p$ (with implicit sentinel $B_P = 64$):

| Index | $P$ | Start subbands $B_0, \ldots, B_{P-1}$ |
|---:|---:|---|
| 0 | 1 | 0 |
| 1 | 3 | 0, 3, 14 |
| 2 | 5 | 0, 1, 3, 9, 23 |
| 3 | 7 | 0, 1, 2, 4, 8, 14, 23 |
| 4 | 9 | 0, 1, 2, 3, 5, 7, 9, 14, 23 |
| 5 | 12 | 0, 1, 2, 3, 4, 6, 8, 11, 14, 18, 23, 35 |
| 6 | 15 | 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 18, 23, 35 |
| 7 | 23 | 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16, 18, 20, 23, 26, 30, 35, 41, 48 |

Each subband $b \in \lbrace 0, \ldots, 63 \rbrace$ copies its enclosing parameter band's coefficient without frequency interpolation:

$$
p_o(b) = \max\lbrace p \mid 0 \le p < P,\ B_p \le b \rbrace, \qquad
\widetilde{T}_{o,d,c,b} = T_{o,d,c,p_o(b)}.
$$

Continuing the 3-band example ($B = 0, 3, 14$): band 0 covers subbands 0–2 (0–1125 Hz, Rs $\times\ 0.6005859375$), band 1 covers 3–13 (1125–5250 Hz, R $\times\ 0.80078125$), and band 2 covers 14–63 (5250–24000 Hz, R $\times\ 0.6005859375$). For the common 12-band partition (index 5):

| $p$ | QMF subbands | Nominal range (Hz) | Nominal width (Hz) |
|---:|---|---:|---:|
| 0 | 0 | 0 – 375 | 375 |
| 1 | 1 | 375 – 750 | 375 |
| 2 | 2 | 750 – 1125 | 375 |
| 3 | 3 | 1125 – 1500 | 375 |
| 4 | 4 – 5 | 1500 – 2250 | 750 |
| 5 | 6 – 7 | 2250 – 3000 | 750 |
| 6 | 8 – 10 | 3000 – 4125 | 1125 |
| 7 | 11 – 13 | 4125 – 5250 | 1125 |
| 8 | 14 – 17 | 5250 – 6750 | 1500 |
| 9 | 18 – 22 | 6750 – 8625 | 1875 |
| 10 | 23 – 34 | 8625 – 13125 | 4500 |
| 11 | 35 – 63 | 13125 – 24000 | 10875 |

---

## 7. Temporal Matrix Interpolation and Subband Reconstruction

### 7.1 Linear Interpolation and First-Appearance Rule

Fixing $(o, c, b)$, abbreviate $\widetilde{T}_ {o,d,c,b}$ as $T_d$, previous frame-end coefficient as $M_-$, and current slot $t$ coefficient as $M_t = [\mathbf{M}_ {b,24f+t}]_ {o,c}$ ($0 \le t < 24$). Linear mode (`joc_slope_idx = 0`) places $M_-$ at slot $-1$:

$$
M_t =
\begin{cases}
M_- + \dfrac{t + 1}{24}(T_0 - M_-), & D = 1,\ 0 \le t < 24,\\
M_- + \dfrac{t + 1}{12}(T_0 - M_-), & D = 2,\ 0 \le t < 12,\\
T_0 + \dfrac{t - 11}{12}(T_1 - T_0), & D = 2,\ 12 \le t < 24.
\end{cases}
$$

Unlike `clipgain` (which starts at $g_{f-1}$ on sample 0), linear matrix interpolation already advances by $1/24$ or $1/12$ on slot 0.

> [!NOTE]
> **First-appearance rule (departure from spec):** [TS 103 420, 6.6.5](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=64) starts from zero history. In `ejoc_renderer_render_frame` (used by `Rebuilder`), per-object flag `has_matrix_history_` sets **$M_- = T_0$ on first appearance** (for $D = 2$, slots 12–23 still ramp $T_0 \to T_1$). Once an object has appeared, later absence zeroes its row and stored history while keeping `has_matrix_history_` set so re-entry ramps from zero. The low-level `ejoc_renderer_process` entry instead starts from zero ($M_t = (t+1)T_0/24$).

### 7.2 Step Mode and Cross-Frame History

Step mode (`joc_slope_idx = 1`) switches instantaneously at slot offsets $\tau_d$ (with $T_{-1} = M_-$, and $M_- = T_0$ on first appearance):

$$
M_t = M_- + \sum_{d=0}^{D-1}(T_d - T_{d-1})\thinspace\mathbf{1}_{\lbrace t \ge \tau_d \rbrace}.
$$

For example, $D = 2$ with $(\tau_0, \tau_1) = (4, 17)$ uses $M_-$ on slots 0–3, $T_0$ on 4–16, and $T_1$ on 17–23.

> [!NOTE]
> **Step boundary offset:** The implementation uses raw 5-bit `joc_offset_ts_bits` directly as $\tau_d$ ($0 \le \tau_0 < 24$, and $\tau_0 < \tau_1 < 24$ for $D = 2$), whereas [TS 103 420, 6.3.4.4](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=59) and [Pseudocode 6](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=64) define `joc_offset_ts` as the raw value plus 1 (a 1-slot shift).

In both modes, $M_{23}$ is saved per $(o, c, b)$ across all 64 subbands so parameter-band resolution changes across frames remain seamless.

### 7.3 Subband Linear Transformation Across Carriers

At every $(b, s)$, real matrix $\mathbf{M}_ {b,s} \in \mathbb{R}^{15 \times C}$ multiplies complex carrier vector $\widehat{\mathbf{x}}_ {b,s} \in \mathbb{C}^C$ independently per bin:

$$
\boxed{
Z_{o,b,s} = [\mathbf{M}_{b,s}\widehat{\mathbf{x}}_{b,s}]_o
= \sum_{c=0}^{C-1} [\mathbf{M}_{b,s}]_{o,c}\thinspace\widehat{X}_{c,b,s}.
}
$$

**Example (continuing Section 6.4 at $b = 8$).** With $D = 1$, linear mode, prior history zero, and $\widehat{X}_ {1,8,24f+11} = 0.5 - 0.25j$, slot $t = 11$ has R weight $(12/24) \times 0.80078125 = 0.400390625$, giving $Z_{o,8,24f+11} = 0.2001953125 - 0.10009765625j$ (or twice that on first appearance without history).

---

## 8. Synthesis QMF Filterbank and Reconstruction Delay

### 8.1 Reordering and 64-Point Forward DFT Modulation

Each of the 15 object slots synthesizes independently (omitting $o$). Undoing Section 4.3's reordering via $U_s[h] = \overline{Z_{2h,s}}$ and $U_s[63 - h] = Z_{2h+1,s}$ ($0 \le h < 32$), an unnormalized 64-point forward DFT followed by post-rotation $e^{-j\pi r/128}$ ($0 \le r < 64$) gives

$$
R_s[r] = e^{-j\pi r/128}\sum_{h=0}^{63} U_s[h]\thinspace e^{-j2\pi rh/64}
= \sum_{\substack{0 \le b < 64 \\
b\text{ even}}} \overline{Z_{b,s}}\thinspace e^{-j\omega_b r}
+ \sum_{\substack{0 \le b < 64 \\
b\text{ odd}}} Z_{b,s}\thinspace e^{j\omega_b r}.
$$

### 8.2 Real Synthesis Matrices and Ten-Slot Overlap-Add

Unpacking $Z_{b,s}$ into $\boldsymbol{\xi}_ s \in \mathbb{R}^{128}$ ($[\boldsymbol{\xi}_ s]_ b = \Re Z_{b,s}$, $[\boldsymbol{\xi}_ s]_ {64+b} = \Im Z_{b,s}$) with $K_{r,b} = \cos(\omega_b r)$ and $L_{r,b} = \sin(\omega_b r)$ gives real matrices $\mathbf{B}_ i \in \mathbb{R}^{64 \times 128}$ ($0 \le i \le 9$) sharing prototype $w_\ell$:

$$
\bigl([\mathbf{B}_i]_{r,b},\ [\mathbf{B}_i]_{r,64+b}\bigr) = 2 w_{64i+r}
\begin{cases}
(K_{r,b},\ -L_{r,b}), & i\text{ even},\\
(-1)^{b+1}(L_{r,b},\ K_{r,b}), & i\text{ odd},
\end{cases}
$$

$$
\boxed{
y_o^{\mathrm{raw}}[64s + r] = \sum_{i=0}^{9} [\mathbf{B}_i \boldsymbol{\xi}_{s-i}]_r
= 2\sum_{i=0}^{9} w_{64i+r}
\begin{cases}
\Re R_{s-i}[r], & i\text{ even},\\
\Im R_{s-i}[r], & i\text{ odd}.
\end{cases}
}
$$

### 8.3 Analytic Proof of Forward-DFT Synthesis

For the unity passthrough reference ($Z_{b,s} = X_{b,s}$, phase off, alignment temporarily omitted), $U_s[h] = \mathcal{F}_ s[h]/128$. Substituting into $2R_s[r]$ yields $\frac{1}{64}\sum_{h=0}^{63} e^{-j2\pi h(r+\ell)/64} = \mathbf{1}_ {\lbrace \ell \equiv -r \pmod{64} \rbrace}$, canceling factors $1/128$, 64, and 2 exactly:

$$
2 R_s[r] =
\begin{cases}
-p_s[0] + j p_s[64], & r = 0,\\
p_s[128 - r] + j p_s[64 - r], & 1 \le r < 64.
\end{cases}
$$

### 8.4 577-Sample Filterbank Peak and 1217-Sample Total Delay

Substituting $2R_s[r]$ into Section 8.2 collects $10 \times 5$ weighted terms at delays $\Delta_{i,r,a} = 64i + r - 63 + q_{i,r} + 128a$—all congruent to $65 \pmod{128}$—yielding reference impulse response $C_r[\delta]$:

$$
(q_{i,r}, \epsilon_{i,r}) =
\begin{cases}
(0, -1), & i\text{ even and }r = 0,\\
(128 - r, 1), & i\text{ even and }r > 0,\\
(64 - r, 1), & i\text{ odd},
\end{cases}
\qquad
C_r[\delta] = \sum_{i=0}^{9}\sum_{a=0}^{4} \mathbf{1}_{\lbrace \Delta_{i,r,a} = \delta \rbrace}\thinspace \epsilon_{i,r}\thinspace w_{64i+r}\thinspace w_{q_{i,r}+128a}.
$$

Direct evaluation on [`qmf_tables.h`](../src/qmf_tables.h) across all 64 positions $r$ places the main peak identically at $\delta = 577 = 65 + 4 \times 128$ with $C_r[577] \in [0.9999998084, 1.0000002815]$ ($C_0[577] = 1.0000002044$, $C_1[577] = 1.0000002815$) and all sidelobes below $0.000223$. Adding the 10-slot (640-sample) alignment gives

$$
D_{\mathrm{PCM}} = 10 \times 64 + 577 = 1217\text{ samples} \approx 25.35\thinspace\mathrm{ms}.
$$

Time-varying mixtures, multi-carrier interference, and the lowest-band FIR can shift individual waveform peaks away from 1217.

---

## 9. LFE Path, Output Level Control, and End-to-End Example

### 9.1 Independent LFE Path

LFE bypasses the matrix and reads the double-precision `clipgain`-scaled LFE delay line at lag 1217:

$$
y_{\mathrm{LFE}}^{\mathrm{raw}}[n] = u_{\mathrm{LFE}}[n - 1217] = G[n - 1217]\thinspace x_{\mathrm{LFE}}[n - 1217].
$$

### 9.2 Output Clamping, User Gain, and Three Gain Mechanisms

With `float32` user scale $S = 10^{g_{\mathrm{dB}}/20}$, $\operatorname{clip}(x) = \min(1, \max(-1, x))$, and `float32` rounding $\operatorname{fl}_{32}(\cdot)$,

$$
y_0[n] = \operatorname{fl}_{32}\bigl(S\thinspace\operatorname{clip}(y_{\mathrm{LFE}}^{\mathrm{raw}}[n])\bigr), \qquad
y_{o+1}[n] = \operatorname{fl}_{32}\bigl(S\thinspace\operatorname{clip}(y_o^{\mathrm{raw}}[n])\bigr), \qquad 0 \le o < 15.
$$

Clamping does not commute with $S$, so positive $g_{\mathrm{dB}}$ can still exceed $[-1, 1]$. Summary of all three gain layers:

| Gain source | Granularity | Point of application |
|---|---|---|
| ID14 `clipgain` | Per frame, 256-sample ramp | Before carrier delay/analysis and before 1217-sample LFE delay |
| User `gain_db` | Session constant | After synthesis/LFE delay and after $[-1, 1]$ clamp |
| ID11 object gain | Per object OAMD block | Forwarded in metadata (applied by speaker renderer, stored in masters, unused by Rosella) |

### 9.3 End-to-End Two-Frame Worked Example

Feed two 5.1 PCM frames ($f = 0, 1$) directly at decoder output with synthetic metadata from [`test_rebuilder.cpp`](../tests/test_rebuilder.cpp) ($k = 3$, frame 0 seq 1, `clipgain` $(4, 0)$, object 0 only: 1 band, 1 point, coarse dense linear, diffs $(1, 0, 0, 0, 0)$; frame 1 seq 2, `clipgain` $(5, 0)$; user gain $0\thinspace\mathrm{dB}$). Input is zero except $L = 0.5$ and $\mathrm{LFE} = 0.25$ at frame 1, $m = 128$ ($n_0 = 1664$):

1. Gain ramps $1 \to 2$, so $G[1664] = 1.5$, giving $u_0[1664] = 0.75$ and $u_{\mathrm{LFE}}[1664] = 0.375$; L delays 640 samples to $n = 2304$ ($s = 36, r = 0$).
2. At $s = 36$ ($N_{36} = 2367, \ell = 63, w_{63} \approx 0.00313351932$), $X_{0,0,36} \approx -4.50588 \times 10^{-7} - 1.83549 \times 10^{-5}j$.
3. Constant weight $\alpha = 820/4096$ holds across both frames; main peak lands at $n_0 + 1217 = 2881$ (frame 1, $m = 1345, r = 1$):

| Plane | Analytical value at frame 1, $m = 1345$ | Measured `float32` output |
|---|---:|---:|
| 0 (LFE) | $0.25 \times 1.5 = 0.375$ | `0.375` |
| 1 (Object 0) | $0.75 \times (820/4096) \times 1.00000028149$ | `0.15014652907848` |

---

## 10. Cross-Frame State Machine and Error Recovery

### 10.1 Input Validity Tiers

- **Fatal errors**: truncated syncframe, ambiguous multi-candidate EMDF container, incomplete 30-bit ID14 fixed header, unsupported $k \notin \lbrace 0, \ldots, 4 \rbrace$, cross-layer carrier-dimension contradiction, or zero valid groups in the entire stream.
- **Recoverable damaged frames**: payload truncation after the 30-bit header, more than 15 declared objects, unknown parameter-band index, invalid step offsets, or trailing full padding bytes.

### 10.2 Five-State Sequence Machine

In ID14's 10-bit sequence counter ([TS 103 420, p. 58](https://www.etsi.org/deliver/etsi_ts/103400_103499/103420/01.02.01_60/ts_103420v010201p.pdf#page=58)), 0 denotes stream/splice start and normal tracking increments by 1 (wrapping $1023 \to 1$):

| Kernel state | Output strategy | Next transition |
|---|---|---|
| 0: No history | Initial passthrough (delayed core channels) | First valid frame $\to$ 1 |
| 1: Tracking | Normal matrix per §7 | Valid consecutive $\to$ 1; sequence jump $\to$ 4; damaged $\to$ 2 (count = 1) |
| 2: Short damage | Hold previous frame-end matrix | Valid $\to$ 1; 6th consecutive damaged frame $\to$ 3 |
| 3: Sustained hold | Hold previous frame-end matrix | Valid resync $\to$ 1; damaged stays 3 (no forced mute) |
| 4: Hard cut | Zero all 16 output planes | Valid non-zero resync $\to$ 1; damaged $\to$ 2 (count = 1) |

Priority overrides: (1) valid sequence 0 after tracking begins triggers state 4 (hard cut); (2) a frame group with no JOC container stays in state 0 if untracked, or jumps straight to state 3 (hold) if already tracked rather than reverting to core passthrough; (3) the public PCM session fixes layout at first valid group and errors on mid-stream layout changes.

### 10.3 Four Signal Paths

- **Normal**: Sections 3–9; absent objects zero their row and history.
- **Hold**: fixes $[\mathbf{M}_ {b,s}]_ {o,c} = M_-$ applied to **newly analyzed** carrier subbands; matrix history and `clipgain` freeze while analysis, synthesis, and LFE delay lines keep advancing.
- **Hard cut**: feeds zero subbands to synthesis, overwrites all 16 output planes with zeros, zeroes matrix history while keeping `has_matrix_history_` set (next linear frame fades in from zero), and still applies valid `clipgain`.
- **Initial passthrough**: writes 1217-sample delayed core PCM (LFE, L, R, C, Ls, Rs, extra pair) to planes 0–7 (zeros elsewhere) scaled by user gain $S$ without clamping.

`finish_metadata` emits exactly one output frame per input group without appending silence.

---

## 11. OAMD (ID11) Scene, Object Identity, and Timing

### 11.1 Programme Declarations and Plane Mapping

`Scene::objects` lists Bed, ISF, and dynamic declarations in order. Forming the ascending list $I$ of all declaration indices except LFE and LFE2, both LFE labels map to plane 0 while full-band slot $o$ (plane $o + 1$) pairs with declaration $I[o]$ wherever both exist. When a group has no paired container, `metadata` is empty; when ID11 parses cleanly despite a truncated ID14 hold frame, the scene still updates.

### 11.2 Time Blocks, Ramps, and the 1473-Sample Default Offset

Each scene carries $K \in \lbrace 1, \ldots, 8 \rbrace$ blocks ($k' = 0, \ldots, K - 1$). With element offset $e \in \lbrace 0, 8, 16, 18, 24 \rbrace$ (or 5-bit explicit), 6-bit block factor $l_{k'}$ (`block_offset_samples` $= e + 32 l_{k'}$), and outer offset $n_{\mathrm{outer}}$, raw event time is $T_{k'} = 1536f + n_{\mathrm{outer}} + e + 32 l_{k'}$. Ramp duration $L_{k'}$ encodes $0, 512, 1536$, an 11-bit explicit value, or a 4-bit table entry from `{32, 64, 128, 256, 320, 480, 1000, 1001, 1024, 1600, 1601, 1602, 1920, 2000, 2002, 2048}`.

**Decomposition of the 1473-sample offset.** In the long-window example, the FFmpeg 8.0 E-AC-3 encoder pads the input by one audio block ($L = 256$ samples, `initial_padding = AC3_BLOCK_SIZE`). The [native decoder](../../eac3_decoder/docs/eac3-decoder-math.en.md#93-gain-placement-within-overlap-add) adds the previous window's tail to the current window's first half. Keeping the full output from sample 0 preserves the one-block offset, so $d[La + r] = p[La + r - L] + \varepsilon[La + r]$ ([TS 102 366, J.1.3.2–4](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=239)). Adding the 1217-sample reconstruction delay gives

$$
D_{\mathrm{core}} = 256, \qquad
D_{\mathrm{PCM}} = 640 + 577 = 1217, \qquad
D_m = D_{\mathrm{core}} + D_{\mathrm{PCM}} = 1473
$$

($\approx 5.333\thinspace\mathrm{ms}$, $25.354\thinspace\mathrm{ms}$, and $30.688\thinspace\mathrm{ms}$ at 48 kHz; dependent substreams advance in parallel without adding another block). Impulse checks at $n = 1664$ with constant L weight $820/4096$:

| Path | Input impulse | Decoded core PCM peak | Reconstructed object peak | Total offset |
|---|---:|---:|---:|---:|
| Direct 5.1 PCM | 1664 | 1664 | 2881 | 1217 |
| 5.1 E-AC-3 raw stream | 1664 | 1920 | 3137 | 1473 |
| 7.1 dual-substream test | 1664 | 1920 | 3137 | 1473 |

Never inject extra silence into PCM; `object_delay_samples` ($D_m = 1473$) shifts only downstream event alignment on the 32-sample grid $T^\ast_{k'} = 32\lfloor (T_{k'} + D_m + 15)/32 \rfloor$ (verify separately if a custom decoder trims initial padding).

### 11.3 Spatial Coordinates and High-Precision Refinement

Coarse grid integers $(i_x, i_y, i_z) \in [0, 62] \times [0, 62] \times [-15, 15]$ (with 3-bit differential codes mapping $0\ldots 7$ to $0, 1, 2, 3, -4, -3, -2, -1$) encode into Q15 via $Q(a, d) = \min(32767, \lfloor 32768a/d + 1/2 \rfloor)$ and $\eta(x) = -1$ ($x < 0$) or $1$ ($x \ge 0$):

$$
q_x = Q(i_x, 62), \qquad q_y = Q(i_y, 62), \qquad q_z = \eta(i_z)\thinspace Q(|i_z|, 15).
$$

When 2-bit per-axis refinement $\delta \in \lbrace 1, 2, -1, -2 \rbrace$ (0 if absent) is present, coarse indices recover via $i_x = 31 + \eta(\Delta_x)\lfloor 62|\Delta_x|/32768 + 1/2 \rfloor$ ($\Delta_x = q_x - 16384$) and $i_z = \eta(q_z)\lfloor 15|q_z|/32768 + 1/2 \rfloor$, then refine onto 310/75 steps using $P_{[l,h]}(x) = \min(h, \max(l, \lfloor x + 1/2 \rfloor))$:

$$
\begin{aligned}
q'_x &= P_{[0,32767]}\left(\frac{32768(5i_x + \delta_x)}{310}\right), \\
q'_y &= P_{[0,32767]}\left(\frac{32768(5i_y + \delta_y)}{310}\right), \\
q'_z &= \eta(i_z)\thinspace P_{[-32767,32767]}\left(\frac{32768\thinspace\eta(i_z)(5i_z + \delta_z)}{75}\right).
\end{aligned}
$$

### 11.4 Object Gain, Size, and Other Attributes

Q12 gain $q_g$ ($4096 \leftrightarrow 1$): code 0 gives 4096, code 1 gives 0, code 3 copies the previous declaration in the same block (4096 if first, 0 if inactive), and code 2 reads 6-bit $c_g \in \lbrace 0, \ldots, 63 \rbrace$ with $g_i = 15 - c_g$ ($c_g < 15$) or $14 - c_g$ ($c_g \ge 15$, skipping 0 dB) and $q_g = \lfloor 4096 \cdot 10^{g_i/20} \rfloor$ (e.g., $c_g = 20 \Rightarrow -6\thinspace\mathrm{dB} \Rightarrow q_g = 2052$). Priority defaults to 32767 (explicit 5-bit code $\times 1024$); inactive blocks zero gain and priority. 5-bit sizes map via $Q(c_s, 31)$. Zone, elevation enable, snap, divergence, and programme trim pass through unchanged.

---

## 12. Specification Departures, Verification, and Scope

### 12.1 Summary of Departures from ETSI TS 103 420 V1.2.1

| Topic | Section | ETSI TS 103 420 V1.2.1 | Implementation |
|---|---|---|---|
| `clipgain` formula | §3.1 | $1 + (y_{\mathrm{cg}}/32)\thinspace 2^{x_{\mathrm{cg}}-4}$ | $2^{x_{\mathrm{cg}}-4}(1 + y_{\mathrm{cg}}/32)$ |
| Sparse differential recursion | §6.2 | Add adjacent channel symbols; inactive $= 50(1+q)$; same-channel history | Accumulate $a_p$; inactive $= H = 48(1+q)$; cross-channel $\kappa_{p-1}$ |
| First-appearance history | §7.1 | Zero initial matrix | $M_- = T_0$ on first appearance (`ejoc_renderer_render_frame`) |
| Step switch index | §7.2 | `joc_offset_ts` $=$ raw $+ 1$ | Raw 5-bit field $\tau_d \in [0, 23]$ |
| Maximum objects | §6.1, §10.3 | Max field 15 (16 objects) | 15 full-band slots; 16 triggers clamped status |
| Mid-stream missing container | §10.2 | §8.2 transport requirements | Enters hold state (state 3) once tracked |

### 12.2 Verification Methods and Limitations

Source implementations live in [`rebuilder.cpp`](../src/rebuilder.cpp), [`joc_parser.cpp`](../src/bitstream/joc_parser.cpp), [`reconstruction_kernel.cpp`](../src/reconstruction_kernel.cpp), and [`oamd_parser.cpp`](../../oamd/src/oamd_parser.cpp). Bitstream tables cross-check against ETSI specs and `prot64`; FFT equivalence and unity passthrough are proved algebraically; prototype responses, 21-tap FIR responses, 577/1217 delays, the two-frame worked example, and 256/1473 impulse offsets are verified numerically in [`test_rebuilder.cpp`](../tests/test_rebuilder.cpp). Equations assume exact real/complex arithmetic; finite-precision rounding, time-varying matrices, and custom decoder padding behavior remain outside unity-path guarantees.

---

## Appendix A. 21-Tap Complex FIR Coefficients for Subband 0

In Section 5.3, $h_i = 2(b_i^{\mathrm{dc}} + j a_i^{\mathrm{dc}})$ ($0 \le i \le 20$) with even symmetry $a_i^{\mathrm{dc}} = a_{20-i}^{\mathrm{dc}}$ and $b_i^{\mathrm{dc}} = b_{20-i}^{\mathrm{dc}}$ for $11 \le i \le 20$:

| $i$ | $a_i^{\mathrm{dc}}$ (`kLowBandHalfTapImag`) | $b_i^{\mathrm{dc}}$ (`kLowBandHalfTapReal`) |
|---:|---:|---:|
| 0 | $-0.0006242550443857908$ | $0.0013996040215715766$ |
| 1 | $-0.0019234686624258757$ | $0.003839150769636035$ |
| 2 | $-0.0042654648423194885$ | $0.007512642536312342$ |
| 3 | $-0.008168308064341545$ | $0.012419373728334904$ |
| 4 | $-0.014327201060950756$ | $0.018367428332567215$ |
| 5 | $-0.023759860545396805$ | $0.0249701626598835$ |
| 6 | $-0.03757232800126076$ | $0.03167900815606117$ |
| 7 | $-0.05577569454908371$ | $0.03785000368952751$ |
| 8 | $-0.07568276673555374$ | $0.04283412545919418$ |
| 9 | $-0.09172472357749939$ | $0.04607561603188515$ |
| 10 | $-0.5979374051094055$ | $0.047200120985507965$ |

## Appendix B. Real-Signal DC Gain After Lowest-Band Filtering

Although $|F_0(0)| = |1.002189 - 2.451171j| > 2$ in the complex subband, substituting steady-state unit DC input on Ls (unity matrix, unity gain, phase on) into Section 8 yields $X_b = H_b(0)$, $Z_b = F_b H_b$ ($F_0 = F_0(0)$, $F_b = -j$ for $1 \le b < 64$), and slot-averaged real DC output

$$
\bar{y} = \frac{2}{64}\sum_{b=0}^{63}\Re\left\lbrace Z_b\sum_{r=0}^{63}\bigl(p[r] + j(-1)^b p[64 + r]\bigr)e^{j\omega_b r}\right\rbrace
= -4\sum_{b=0}^{63}\Re(F_b H_b^2).
$$

For $\tilde{w}_ \ell = (-1)^{\lfloor \ell / 128 \rfloor} w_\ell$, checking the window table confirms $\tilde{w}_ 0 = 0$ and $\tilde{w}_ {640-\ell} = \tilde{w}_ \ell$ ($1 \le \ell < 640$). Pairing $\ell$ and $640 - \ell$ at $\nu = 0$ factors out $e^{j320\omega_b} = e^{j5(2b+1)\pi/2} = \pm j$, proving every $H_b(0)$ is purely imaginary ($H_b^2 = -|H_b|^2$). Consequently bands 1–63 ($\Re(-j) = 0$) cancel identically and only band 0 contributes:

$$
\bar{y} = 4|H_0(0)|^2 \Re F_0(0) \approx 4(0.5000410569)^2 \times 1.002188704 \approx 1.00235330.
$$

Feeding 5 frames of constant 0.125 on Ls with weight $820/4096$ yields normalized frame-5 mean `1.00235330` (matching theory); with phase shift off ($F_b = 1$), prediction $4\sum_b |H_b|^2 \approx 1.00016424$ matches measured `1.00016425`. The large imaginary part of $F_0(0)$ therefore does not amplify steady-state real DC level.

## Appendix C. Segmented Verification of Core PCM and Reconstruction Delays

Ten frames of 48 kHz 5.1 PCM were generated with impulses (0.5 on L, 0.25 on LFE) at six sample indices, tested across (1) direct PCM, (2) FFmpeg 8.0 640 kbit/s E-AC-3 encoding decoded from syncframe 0 without trimming via the [Decoder](../../eac3_decoder/README.en.md#native-decoding-and-container-input), and (3) the same independent substream paired with a 7.1 dependent substream. All three ran through a fixed L weight $820/4096$ at unity `clipgain` and user gain:

| Pre-encode L impulse | Object peak (direct PCM) | Decoded L peak (5.1 & 7.1) | Reconstructed object peak (5.1 & 7.1) |
|---:|---:|---:|---:|
| 0 | 1217 | 256 | 1473 |
| 1664 | 2881 | 1920 | 3137 |
| 4547 | 5764 | 4803 | 6020 |
| 7423 | 8640 | 7679 | 8896 |
| 9281 | 10498 | 9537 | 10754 |
| 12036 | 13253 | 12292 | 13509 |

Every object peak trails decoded core PCM by exactly 1217 samples and pre-encoded input by 1473 samples (256 + 1217). Lossy band-limited LFE peaks shift by 251–258 samples in decoded PCM and precisely +1217 samples across reconstruction. Comparing continuous vs. mid-stream 7.1 decoding shows max absolute difference 0.084–0.112 in the first 256 samples and $< 9 \times 10^{-6}$ in the remaining 1280 samples, showing inter-frame MDCT overlap history affects block 0 without independently fixing pre-encode time origin. Calibrating OAMD for a specific programme requires ground-truth synchronized events and verifying whether the container or decoder trims initial padding.
