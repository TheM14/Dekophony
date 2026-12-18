# Mathematical Model of E-AC-3 Multichannel Decoding

[中文](eac3-decoder-math.md) · [Module README](../README.en.md) · [Streaming API](../include/dekophony/eac3_raw.h) · [Core PCM frames](../README.en.md#pcm-frame-format-and-channel-order) · [JOC object reconstruction](../../joc_rebuilder/docs/joc-rebuilder-math.en.md)

Enhanced AC-3 (E-AC-3) represents each audio channel's waveform as a time-varying discrete spectrum. For every frequency bin, the bitstream encodes an **exponent** specifying the amplitude scale and a **mantissa** specifying the signed normalized coefficient at that scale. Decoding revolves around two tightly coupled problems: because quantization is variable-length, the decoder must first determine the exact bit width of every mantissa to locate subsequent bit boundaries; and because transform coefficients are transmitted block by block, windowed inverse transforms must be overlapped and added across adjacent blocks to reconstruct a continuous time-domain waveform.

The first problem is solved by an integer bit-allocation algorithm executed identically at encoder and decoder from the transmitted spectral envelope and control parameters. The second is solved by a time-domain aliasing cancellation (TDAC) overlapped transform: each block's 256 real spectral coefficients expand to 512 windowed time-domain samples, with adjacent blocks contributing half each to produce 256 new output samples. A single bit-alignment error corrupts all subsequent mantissa boundaries, while losing a single overlap-add tail alters the waveform of the following block.

This document follows the signal path of [`RawDecoder`](../src/eac3_raw.cpp). Sections 1–3 establish timeslices, active spectral ranges, and mantissa bit widths; Sections 4–7 recover real-valued channel spectra; Sections 8–10 perform time-domain synthesis, level control, and cross-block processing; Section 11 traces two consecutive mono syncframes from a 5-bit grouped codeword through cross-frame PCM samples; and Section 12 specifies discrete channel routing and the handoff to the file adapter and JOC rebuilder.

Throughout, normative specifications, mathematical derivations, and implementation conventions are kept distinct. Bitstream syntax and coding tools follow [ETSI TS 102 366 V1.4.1](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf) Clauses 4–6 and Annex E, together with [ATSC A/52:2018](https://www.atsc.org/wp-content/uploads/2015/03/A52-2018.pdf) Sections 5–7 and Annex E (referred to below as the ETSI and ATSC paths; their differences in half-rate operation and enhanced coupling directly affect bit consumption). Floating-point precision, the ATSC half-rate hearing-threshold approximation, pseudorandom generator seeding, and error concealment follow this module's implementation.

---

## 1. Syncframes, Timeslices, and Channel Identity

### 1.1 Compressed Byte Length and Sample Time

Starting from the syncword `0x0B77`, the E-AC-3 `frmsiz` field gives the number of 16-bit words in the syncframe minus one. Letting $u$ denote this field value, the syncframe byte length $L$ and bit length $N$ are

$$
L = 2(u + 1), \qquad N = 8L.
$$

The [syncframe reader](../src/eac3_reader.cpp) extracts bits in big-endian (most-significant-bit-first) order. Let $d_i \in \lbrace 0, \ldots, 255 \rbrace$ be byte $i$ and $p \in \lbrace 0, \ldots, N - 1 \rbrace$ be the bit cursor relative to the syncword. Bit $p$ has value

$$
b(p) = \left\lfloor \frac{d_{\lfloor p/8 \rfloor}}{2^{7 - (p \bmod 8)}} \right\rfloor \bmod 2.
$$

An unsigned $w$-bit field evaluates to $\sum_{i=0}^{w-1} b(p + i) 2^{w - 1 - i}$ and advances the cursor by $w$ bits. Denote by $s_w(v)$ the two's-complement signed interpretation of the same $w$-bit integer $v$:

$$
s_w(v) =
\begin{cases}
v, & 0 \le v < 2^{w-1},\\
v - 2^w, & 2^{w-1} \le v < 2^w.
\end{cases}
$$

Each substream syncframe carries $B$ audio blocks at sample rate $F_s$, advancing **256 samples per channel per block**. For full sample rates, `fscod` values 0, 1, and 2 map to 48, 44.1, and 32 kHz, and the following 2-bit `numblkscod` selects $B$:

| `numblkscod` | Blocks $B$ | New samples per channel $256B$ | Duration at 48 kHz |
|---|---:|---:|---:|
| `00` | 1 | 256 | $5\frac{1}{3}$ ms |
| `01` | 2 | 512 | $10\frac{2}{3}$ ms |
| `10` | 3 | 768 | 16 ms |
| `11` | 6 | 1536 | 32 ms |

When `fscod = 3`, the default `Standard::Etsi2017` rejects it as reserved. Under `Standard::Atsc2018`, the next two bits are parsed as `fscod2`, where 0, 1, and 2 select 24, 22.05, and 16 kHz with $B = 6$ fixed. Both interpretations consume 4 bits, so the channel mode `acmod` always starts at bit 36.

Compressed length determines only the byte boundary of the next syncframe. The audio duration is $256B / F_s$ seconds, yielding an average substream bit rate of $8L F_s / (256B)$ bit/s (e.g., a 3072-byte six-block frame at 48 kHz spans 32 ms at 768 kbit/s).

### 1.2 Shared Sample Clock Across Substreams

An independent substream defines a standalone programme; following dependent substreams add new channels or replace existing ones. Independent substream 0 begins each new **timeslice**. Within a timeslice, independent substreams are ordered by programme index, and each new independent substream resets its associated dependent substream numbering to 0. Converted streams (`strmtyp = 2`) occupy an independent slot; the current implementation rejects dependent substreams following a converted stream.

Let $P_f$ be the first sample index of timeslice $f$, anchored at $P_0$. Every syncframe within timeslice $f$ must share the same $F_s$ and block count $B_f$. Block index $b$, intra-block sample index $n$, and the next timeslice start satisfy

$$
\begin{aligned}
t(f, b, n) &= P_f + 256b + n, \qquad 0 \le b < B_f, \quad 0 \le n < 256,\\
P_{f+1} &= P_f + 256 B_f.
\end{aligned}
$$

For example, when an independent substream carries 5.1 and a dependent substream adds two rear surrounds, the two syncframes appear sequentially in the bitstream yet all eight decoded channels share the exact same 1536 sample instants. Counting the dependent frame toward duration would introduce a 32 ms clock error starting at the second timeslice.

### 1.3 Coding Order and Channel Positions

`acmod` defines the transmission order of full-band channels; when `lfeon = 1`, the low-frequency effects (LFE) channel follows them:

| `acmod` | Mode | Full-band coding order |
|---:|---|---|
| 0 | Dual mono | Ch1, Ch2 |
| 1 | 1/0 | C |
| 2 | 2/0 | L, R |
| 3 | 3/0 | L, C, R |
| 4 | 2/1 | L, R, Cs |
| 5 | 3/1 | L, C, R, Cs |
| 6 | 2/2 | L, R, Ls, Rs |
| 7 | 3/2 | L, C, R, Ls, Rs |

When a dependent substream carries `chanmap`, [`positions`](../src/eac3_parser.cpp) expands the 16-bit mask from MSB to LSB using the table below. Paired positions occupy one flag bit and expand to two channels; the expanded count must equal the frame's full-band channel count plus `lfeon`.

| Bit | Position | Bit | Position | Bit | Position | Bit | Position |
|---:|---|---:|---|---:|---|---:|---|
| 15 | L | 11 | Rs | 7 | Ts | 3 | Vhc |
| 14 | C | 10 | Lc, Rc | 6 | Lsd, Rsd | 2 | Lts, Rts |
| 13 | R | 9 | Lrs, Rrs | 5 | Lw, Rw | 1 | LFE2 |
| 12 | Ls | 8 | Cs | 4 | Vhl, Vhr | 0 | LFE |

Decoding separates two indices. **Waveform history** is keyed by `(substream slot, speaker position)`—slot 0 for the independent substream and slot $d + 1$ for dependent substream $d$—whereas **output routing** is keyed solely by speaker position. When a dependent substream replaces an existing position, output switches to the dependent slot while the independent substream continues updating its own overlap-add tail. If Ls temporarily switches to a dependent stream and later reverts to the independent stream, the independent slot still holds its own 256-sample tail.

### 1.4 Frame Boundaries, CRC, and Auxiliary Data

The [CRC check](../src/eac3_syncframe.h) uses generator polynomial $x^{16} + x^{15} + x^2 + 1$ initialized to zero. Skipping the two-byte syncword, all remaining bytes including the trailing CRC are fed through a 256-entry byte lookup table $T$ (precomputed by eight shift-and-XOR steps):

$$
R' = \bigl((256R) \bmod 2^{16}\bigr)
\mathbin{\oplus} T\left[\left\lfloor R / 256 \right\rfloor \mathbin{\oplus} d\right].
$$

E-AC-3 requires a zero remainder at the end of the syncframe. For an AC-3 core frame, $L$ is derived from sample-rate and bit-rate codes with $B = 6$ fixed, and the partial CRC over the first $2(\lfloor L/4 \rfloor + \lfloor L/16 \rfloor)$ bytes must also evaluate to zero.

After reading `bsid`, the E-AC-3 header cursor stands at bit 45. The decoder reads bitstream information (BSI) forward from bit 45 while computing the audio-data upper bound backward from the frame end: if `auxdatae` at bit $N - 18$ is 0, the upper bound is $N - 18$; otherwise a 14-bit length $a$ is read at bit $N - 32$, assigning $[N - 32 - a, N - 32)$ to auxiliary data and moving the audio upper bound back to $N - 32 - a$.

Within BSI, `addbsi` spans $8(\mathrm{addbsil} + 1)$ bits; within each block, `skip` spans $8\thinspace\mathrm{skipl}$ bits; trailing auxiliary data spans $a$ bits directly. All three record bit offsets and lengths relative to the syncword so metadata consumers can inspect raw payloads while the audio cursor advances cleanly to the next syntax element.

---

## 2. Spectral Ranges and Exponent Expansion

### 2.1 Intra-Frame Dependency Order

Each audio block builds a 256-bin real spectrum ($k = 0, \ldots, 255$) per output channel. Because high-frequency bins may be shared via coupling or synthesized via spectral extension (SPX), the decoder must establish each coding channel's active frequency interval before reading exponents.

[`Parser::control`](../src/eac3_parser.cpp) expands frame-level headers into $B$ block plans indicating coupling-strategy updates, coupling presence, and exponent strategies (unchanged blocks inherit prior coupling participation). Each E-AC-3 block is then parsed in dependency order:

| Stage | Quantities decoded | Effect on downstream stages |
|---|---|---|
| Block prefix | Block-switch flags, dither flags, dynamic range words | Selects IMDCT length, zero-bit dithering, and playback gain |
| Spectral extension (SPX) | Source pool and high-frequency target bands | Sets the upper bound of coded spectrum |
| Coupling & rematrixing | Shared range, participating channels, coordinates, rematrix bands | Sets each channel's independent coding upper bound |
| Exponents & bit allocation | Per-bin scales and quantization pointers | Determines bit width and grouping of every mantissa |
| Mantissas | Quantized scalars or cross-block transform vectors | Reconstructs independent, coupled, and LFE spectra |

When block-switching syntax is disabled, all channels default to long transforms; when per-channel dither syntax is omitted, all full-band channels default to dithering enabled.

### 2.2 Three Frequency Boundary Maps

All frequency intervals are half-open $[a, b)$. Letting $i$ denote a tool-specific subband index, three boundary functions map subbands onto the common 256-bin index $k$:

$$
\begin{aligned}
S(i) &= 25 + 12i &&\text{(SPX)},\\
C(i) &= 37 + 12i &&\text{(CPL)},\\
E(i) &=
\begin{cases}
13 + 6i, & 0 \le i < 4,\\
37 + 12(i - 4), & 4 \le i \le 22
\end{cases}
&&\text{(ECPL)}.
\end{aligned}
$$

Standard coupling (CPL) uses 12-bin subbands; enhanced coupling (ECPL) prepends four 6-bin subbands over $[13, 37)$ before joining the CPL grid; SPX sits one 12-bin subband below CPL.

Given SPX start/end codes $u, v$ and copy-source start code $r$, the target range is $[S(s), S(z))$ and the source pool is $[S(r), S(s))$, where

$$
s = \begin{cases}
u + 2, & u < 6,\\
2u - 3, & u \ge 6,
\end{cases}
\qquad
z = \begin{cases}
v + 5, & v < 3,\\
2v + 3, & v \ge 3.
\end{cases}
$$

CPL takes its starting subband directly from `cplbegf`, whereas ECPL maps $h = \mathrm{ecplbegf}$ via

$$
i_0 =
\begin{cases}
2h, & h < 3,\\
h + 2, & 3 \le h < 13,\\
2h - 10, & 13 \le h \le 15.
\end{cases}
$$

Without SPX, CPL and ECPL end at subbands $\mathrm{cplendf} + 3$ and $\mathrm{ecplendf} + 7$. With SPX active, their end subbands become $s - 1$ and $s + 3$, joining seamlessly at the SPX start bin:

$$
C(s - 1) = 37 + 12(s - 1) = 25 + 12s = E(s + 3) = S(s).
$$

For example, when $s = 5$, CPL ends at subband 4 and ECPL at subband 8; both stop at bin 84, and SPX begins at bin 85.

Adjacent subbands may merge into a single coordinate band. Letting $J_i = 1$ indicate that subband $i$ merges with subband $i - 1$ (with the first subband $i_0$ always starting a new band), the number of coordinate bands spanning $[i_0, i_1)$ is

$$
K = 1 + \sum_{i=i_0 + 1}^{i_1 - 1} (1 - J_i).
$$

Band merging changes the count of transmitted amplitude, phase, or noise parameters without altering the total bin count. The 50 bit-allocation bands in Section 3 are an independent partition and must not be confused with coordinate bands.

### 2.3 Active Spectral Intervals and Exponent Strategies

Let $[k_0, k_1)$ be the shared coupling interval. A full-band channel's independently coded interval starts at bin 0 and ends at $M_c$:

$$
M_c =
\begin{cases}
k_0, & \text{coupled in current block},\\
S(s), & \text{SPX only},\\
73 + 3\thinspace\mathrm{chbwcod}, & \text{independent bandwidth}.
\end{cases}
$$

With `chbwcod` $\in \lbrace 0, \ldots, 60 \rbrace$, the maximum independent upper bound is 253. The coupling channel codes $[k_0, k_1)$ and LFE codes $[0, 7)$. Unpopulated bins initialize to zero; bins outside the active interval differ from zero-bit bins inside it, because only the latter can receive dither noise.

Exponent strategies are transmitted either per block or—in six-block frames—as a 5-bit partition word indicating breaks across the five inter-block boundaries. Scanning MSB to LSB, each `1` closes a segment (block 5 always closes the last segment). The first block of each segment sends fresh exponents while subsequent blocks reuse them. For segment length $m$, the strategy code $a$ and per-differential bin repeat factor $r$ are:

| Segment length $m$ | Strategy | Strategy code $a$ | $r = 2^{a-1}$ |
|---:|---|---:|---:|
| 1 | D45 | 3 | 4 |
| 2, 3 | D25 | 2 | 2 |
| 4, 5, 6 | D15 | 1 | 1 |

For example, `00101` breaks after blocks 2 and 4, giving segment lengths 3, 2, 1 and strategy codes $(2, 0, 0, 2, 0, 3)$. Strategy 0 reuses prior exponents without consuming bits; a channel's first appearance must transmit fresh exponents, and reuse requires identical spectral intervals. Longer temporal reuse permits finer frequency resolution in the leading block.

### 2.4 Base-5 Exponent Expansion from 7-Bit Groups

Dequantization takes the form $X[k] = m[k] 2^{-e[k]}$. Because spectral envelopes vary smoothly across adjacent bins, differential exponents lie in $\lbrace -2, -1, 0, 1, 2 \rbrace$; three consecutive differentials yield $5^3 = 125$ combinations packed into a single 7-bit unsigned word $w \in \lbrace 0, \ldots, 124 \rbrace$.

[`read_exponents`](../src/eac3_quantization.cpp) unpacks three base-5 digits:

$$
d_0 = \left\lfloor w / 25 \right\rfloor, \qquad
d_1 = \left\lfloor w / 5 \right\rfloor \bmod 5, \qquad
d_2 = w \bmod 5.
$$

Values 125–127 are reserved. Each digit updates the accumulator $a \leftarrow a + d_i - 2$ and writes $a$ to $r$ consecutive bins, constrained to $0 \le a \le 24$ throughout the chain:

- Full-band channels and LFE write the 4-bit initial value $a_0$ to $e[0]$ and start differentials at bin 1.
- The coupling channel initializes $a = 2a_0$ (requiring $2a_0 \le 24$) and writes the first updated value to $e[k_0]$; the seed itself occupies no bin.

For an interval of $D$ exponents ($\delta = 1$ for full-band/LFE, $\delta = 0$ for coupling), the update consumes

$$
N_{\mathrm{exp}} = 4 + 7\left\lceil \frac{D - \delta}{3r} \right\rceil
$$

bits. A partially used trailing group still reads all 7 bits while truncating writes at the interval end. For example, $a_0 = 10$ and $w = 42$ unpack to $(1, 3, 2)$ and deltas $(-1, 1, 0)$: under D25 ($r = 2$), a full-band channel yields $(10, 9, 9, 10, 10, 10, 10)$, whereas a coupling channel with $a_0 = 5$ begins directly with $(9, 9)$.

---

## 3. From Exponents to Mantissa Bit Widths

Let a coding channel span $[\ell, u)$. To locate mantissa $k$ in the bitstream, [`allocate`](../src/eac3_quantization.cpp) reconstructs per-band power from the exponents and models inter-band masking. Excess spectral power above the masking threshold determines quantization precision.

All powers, hearing thresholds, and masking leaks are **integer log-domain codes**. A 1-unit rounding discrepancy across a pointer boundary alters all subsequent bit positions, so every truncation step and summation order is normative.

### 3.1 Log Power and the 50 Bit-Allocation Bands

Incrementing an exponent by 1 halves amplitude and quarters power ($-6\thinspace\mathrm{dB}$), represented by 128 integer steps:

$$
P_k = 3072 - 128 e[k] = 128(24 - e[k]).
$$

Band edges follow $a_0 = 0$, $a_{j+1} = a_j + w_j$, widening with frequency:

| Band $j$ | Bins per band $w_j$ | Bin interval |
|---|---:|---|
| 0–27 | 1 | $[0, 28)$ |
| 28–34 | 3 | $[28, 49)$ |
| 35–40 | 6 | $[49, 85)$ |
| 41–44 | 12 | $[85, 133)$ |
| 45–49 | 24 | $[133, 253)$ |

Let $j(k) = j$ for $a_j \le k < a_{j+1}$. Each channel processes bands $[j(\ell), j(u - 1) + 1)$, accumulating only bins inside $[\ell, u)$ so that a coupling boundary inside a wide band never double-counts independent-channel bins.

Adding two real powers with log codes $x, y$ at scale $s$ yields

$$
s\log_{10}\left(10^{x/s} + 10^{y/s}\right)
= \max(x, y) + s\log_{10}\left(1 + 10^{-\lvert x - y \rvert / s}\right).
$$

Approximating 6 dB as 128 units gives $s = 1280 / 6$. Quantizing $\lvert x - y \rvert$ in steps of 2 and flooring produces a 256-entry table and integer log-addition $\boxplus$:

$$
\begin{aligned}
L_i &= \left\lfloor s\log_{10}\left(1 + 10^{-2i/s}\right) \right\rfloor, \quad 0 \le i \le 255,\\
i(x, y) &= \min\left(255, \left\lfloor \frac{\lvert x - y \rvert}{2} \right\rfloor\right),\\
x \boxplus y &= \max(x, y) + L_{i(x, y)}.
\end{aligned}
$$

Each band initializes $B_j$ to its first active $P_k$ and accumulates upward via $\boxplus$. Because of table flooring, $\boxplus$ is non-associative: summing three bins of 2048 sequentially gives 2112 then (via index 32) 2149, which cannot in general be replaced by a single linear-domain sum.

### 3.2 Fast/Slow Leak and Low-Frequency Compensation

Masking spreads upward across frequency bands via two recursive leak curves: a fast curve starting higher and decaying steeply, and a slow curve starting lower with longer reach.

| Parameter | Code-to-integer mapping | Default |
|---|---|---:|
| Slow decay $d_s$ | $15 + 2q$, $q = 0, \ldots, 3$ | 19 |
| Fast decay $d_f$ | $63 + 20q$, $q = 0, \ldots, 3$ | 83 |
| Slow gain $g_s$ | $(1344, 1240, 1144, 1040)$ | 1240 |
| Fast gain $g_f$ | $128(1 + q)$, $q = 0, \ldots, 7$ | 640 |
| Knee $K$ | $(0, 1792, 2304, 2816)$ | 2304 |
| Floor $f_0$ | $(752, 688, 624, 560, 496, 368, 240, -2048)$ | $-2048$ |

Sequences are zero-indexed; $\lfloor x \rfloor$ floors toward $-\infty$ and $[x]_ + = \max(0, x)$. Channels starting at bin 0 first compute low-frequency compensation $D_j$ with $D_{-1} = 0$. For $0 \le j < 20$ whenever a next active band exists,

$$
D_j =
\begin{cases}
384, & B_{j+1} - B_j = 256, \quad j < 7,\\
320, & B_{j+1} - B_j = 256, \quad j \ge 7,\\
[D_{j-1} - 64]_+, & B_{j+1} < B_j,\\
D_{j-1}, & \text{otherwise}.
\end{cases}
$$

In this single-bin low-frequency region, $B_{j+1} - B_j = 256$ corresponds to an exponent drop of 2. Missing a next active band preserves $D_{j-1}$ so the final LFE bin does not borrow across channels. Bands 20 and 21 apply $D_j = [D_{j-1} - 128]_ +$, and $D_j = 0$ for $j \ge 22$. The coupling channel starts above DC and sets $D_j = 0$ throughout.

For channels starting at band 0, the initial segment sets

$$
F_j = B_j - g_f, \qquad S_j = B_j - g_s, \qquad A_j = F_j - D_j,
$$

where $F_j, S_j$ are fast and slow leaks and $A_j$ is excitation. This initial segment ends after band 6 or at the first $j \ge 2$ where a next active band exists with $B_j \le B_{j+1}$. Starting at the **next band**, recursion proceeds as

$$
\begin{aligned}
F_j &= \max(F_{j-1} - d_f,\ B_j - g_f),\\
S_j &= \max(S_{j-1} - d_s,\ B_j - g_s),\\
A_j &= \max(F_j - D_j,\ S_j).
\end{aligned}
$$

The coupling channel skips the DC initial segment: for first band $j_0$, it seeds $F_{j_0 - 1} = 768 + 256\thinspace\mathrm{cplfleak}$ and $S_{j_0 - 1} = 768 + 256\thinspace\mathrm{cplsleak}$, entering the decay recursion immediately at band $j_0$.

### 3.3 Hearing Threshold, Delta Bit Allocation, and SNR Offset

Comparing excitation against the absolute hearing threshold $H_{r,j}$ (row $r$ indexed by sample rate, table [`hearing`](../src/eac3_tables.h)) and adding one quarter of the deficit below knee $K$ yields the baseline masking threshold:

$$
M_j^{(0)} = \max\left(H_{r,j},\ A_j + \left\lfloor \frac{[K - B_j]_+}{4} \right\rfloor\right).
$$

For ATSC half-rate streams, this module approximates the threshold by selecting row `fscod2` at column $\lfloor j / 2 \rfloor$ and halving (with floor) explicitly transmitted fast/slow decays while retaining table defaults when omitted; this half-band indexing is an implementation convention.

Delta bit allocation (DBA) locally adjusts $M_j^{(0)}$ across segments defined by an offset, length, and 3-bit code $q$:

$$
\Delta(q) = 128
\begin{cases}
q - 4, & 0 \le q < 4,\\
q - 3, & 4 \le q < 8.
\end{cases}
$$

Starting a cursor at the channel's first band $j_0$, each segment advances by its offset, adds $\Delta(q)$ over its length, and continues from the segment end (zero-length segments still advance the offset). Reused DBA segments always reapply their deltas to the current block's fresh $M_j^{(0)}$, yielding $M_j$.

Shared coarse offset $c$ and per-frame/block/channel fine offset $f$ form the SNR offset $O = 64(c - 15) + 4f$. Excluding the all-zero bypass case below, the quantizer shifts the masking curve onto the grid anchored at $f_0$ and computes per-bin table addresses:

$$
\begin{aligned}
V_j &= [M_j - O - f_0]_+,\\
Q_j &= (V_j \mathbin{\mathrm{AND}} \mathtt{0x1FE0}) + f_0,\\
i_k &= \operatorname{clip}_{[0, 63]}
\left(\left\lfloor \frac{P_k - Q_{j(k)}}{32} \right\rfloor\right),
\end{aligned}
$$

where $\operatorname{clip}_{[a, b]}(x) = \min(b, \max(a, x))$. Masking with `0x1FE0` retains bits 5–12, and subtracting/restoring $f_0$ clamps thresholds at or above the floor. Increasing $O$ lowers $Q_j$ and allocates more bits to bin $k$.

### 3.4 Dual Quantization Pointer Tables

Standard quantization uses bit-allocation pointers (BAP), while Adaptive Hybrid Transform (AHT) uses high-efficiency pointers (HEBAP). Both share the 64 addresses $i_k$ with different step-start indices:

| Pointer | Start addresses from pointer 0 upward |
|---|---|
| BAP | 0, 1, 6, 8, 11, 13, 15, 19, 23, 27, 31, 35, 39, 43, 47, 55 |
| HEBAP | 0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 15, 19, 23, 27, 31, 35, 39, 43, 47, 55 |

Letting $T_p$ be the $p$-th start address in the selected row, $p_k = \max\lbrace p : T_p \le i_k \rbrace$. Address 8 thus maps to BAP 3 (7-level scalar) in normal coding and HEBAP 8 (6D GAQ) in AHT coding.

If the block's coarse offset is 0 and **every active coding channel** has fine offset 0, all pointers are forced to 0 directly. Checking only the current channel would erroneously disable allocation while other channels remain active.

---

## 4. Standard Mantissas, Grouped Coding, and Dithering

### 4.1 Mantissa Read Order and Group-Code Lifetime

Whereas the [block parser](../src/eac3_parser.cpp) reads exponents and allocation parameters in coupling → full-band → LFE order, mantissas follow a different interleaved order: full-band channels are read sequentially, the shared coupling spectrum is read immediately after the first coupled full-band channel, remaining full-band channels follow, and LFE is read last.

When a $q$-level quantizer packs $d$ digits $v_0, \ldots, v_{d-1}$ into one codeword $w$,

$$
w = \sum_{a=0}^{d-1} v_a q^{d - 1 - a}, \qquad
v_a = \left\lfloor \frac{w}{q^{d - 1 - a}} \right\rfloor \bmod q,
$$

requiring $\lceil d\log_2 q \rceil$ bits. Codewords with $w \ge q^d$ are reserved; valid digits are consumed MSB-first:

| BAP | Levels $q$ | Digits per word $d$ | Word width (bits) | Valid codeword range |
|---:|---:|---:|---:|---|
| 1 | 3 | 3 | 5 | 0–26 |
| 2 | 5 | 3 | 7 | 0–124 |
| 3 | 7 | 1 | 3 | 0–6 |
| 4 | 11 | 2 | 7 | 0–120 |
| 5 | 15 | 1 | 4 | 0–14 |

Packing three 3-level digits saves 1 bit (5 instead of 6) at the cost of buffering unused digits. Each grouped BAP maintains its own remainder and remaining-digit count across bin, channel, and coupling boundaries for the duration of the audio block, resetting only at the next block. For instance, BAP sequence $(1, 2, 1, 1)$ reads a 5-bit word and a 7-bit word on the first two bins, then draws the two leftover base-3 digits on the next two bins (12 bits consumed total, two base-5 digits still buffered).

### 4.2 Recovering Real Spectral Coefficients

Partitioning $[-1, 1]$ into $q$ equal subintervals and taking the midpoint of subinterval $v$ yields the normalized mantissa for BAP 1–5:

$$
m = -1 + \frac{2v + 1}{q} = \frac{2v + 1 - q}{q}.
$$

Because $q$ is odd, the center level represents exact zero. BAP 6–15 use fixed-width two's-complement scalars of widths $(5, 6, 7, 8, 9, 10, 11, 12, 14, 16)$:

$$
m = 2^{1 - w} s_w(v), \qquad X[k] = 2^{-e[k]} m.
$$

Fixed-width scalars represent $-1$ exactly and reach $1 - 2^{1 - w}$ positively. Applying $2^{-e[k]}$ via `std::ldexp` shifts only the floating-point exponent without additional integer truncation.

### 4.3 Zero-Bit Bin Energy and Pseudorandom Dithering

When $p_k = 0$, the bitstream supplies an exponent but no mantissa. If dithering is disabled for the channel or the bin belongs to LFE, $X[k] = 0$. Otherwise, independent zero-mean noise with variance $1/3$ fills the bin:

$$
X[k] = 2^{-e[k]} \frac{U}{\sqrt{2}}, \qquad
\mathbb{E}\left[X[k]^2\right] = \frac{2^{-2e[k]}}{6}.
$$

Incrementing $e[k]$ halves the injected noise RMS; bins outside the active interval neither inject noise nor advance the RNG.

[`Random::uniform`](../src/eac3_transform.cpp) implements a 64-bit LCG whose upper 24 bits $r_n$ ($M = 2^{24}$) are normalized to zero mean and variance $1/3$:

$$
\begin{aligned}
z_{n+1} &= (6364136223846793005\thinspace z_n + 1442695040888963407) \bmod 2^{64},\\
r_n &= \left\lfloor z_{n+1} / 2^{40} \right\rfloor,\\
U_n &= \frac{2r_n + 1 - M}{\sqrt{M^2 - 1}}.
\end{aligned}
$$

For $r_n$ uniform on $\lbrace 0, \ldots, M - 1 \rbrace$, the numerator has mean 0 and variance $(M^2 - 1) / 3$. SPX (Section 7) multiplies the same generator by $\sqrt{3}$ to obtain unit-variance noise.

Each tool maintains an independent RNG stream (an implementation convention): for programme $p$, substream slot $s$, and `Speaker` enum $c$, define $\nu = 32(9p + s) + c$; mantissa dither, SPX, and ECPL phase streams are seeded with $3\nu + 1$, $3\nu + 2$, and $3\nu + 3$, respectively, isolating tools and channels from one another.

---

## 5. Six-Dimensional Dequantization for Adaptive Hybrid Transform

### 5.1 Inter-Block Correlation and AHT Eligibility

When a bin varies slowly across all six blocks of a frame, applying a second orthogonal transform along the block axis concentrates most energy into the DC-like first component—the basis of the Adaptive Hybrid Transform (AHT).

AHT is permitted only in six-block frames. Per channel, the decoder checks all six block plans: exponents may update at most once, and a coupling channel must remain active across all six blocks with coupling-strategy updates counted toward eligibility. Only eligible channels carry an AHT enable flag.

Across $D$ active bins, the six blocks form a $6 \times D$ matrix. Block 0 reads a 6D transform vector $\mathbf{y}_k$ for every bin, reconstructs all six rows, and caches them; blocks 1–5 consume cached rows without reading further mantissa bits. Pointers follow the HEBAP table (Section 3.4): 0 denotes zero-bit, 1–7 vector quantization (VQ), and 8–19 gain-adaptive scalar quantization (GAQ).

### 5.2 Vector Quantization (VQ)

For HEBAP 1–7, a single $w_p$-bit unsigned index $v$ selects a row from the $956 \times 6$ signed integer codebook $C$ ([merged table](../src/eac3_tables.h)) starting at row offset $o_p$:

| HEBAP $p$ | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---:|---:|---:|---:|---:|---:|---:|
| $w_p$ | 2 | 3 | 4 | 5 | 7 | 8 | 9 |
| Rows $2^{w_p}$ | 4 | 8 | 16 | 32 | 128 | 256 | 512 |
| $o_p$ | 0 | 4 | 12 | 28 | 60 | 188 | 444 |

$$
y_{k,j} = \frac{C[o_p + v, j]}{32768}, \qquad j = 0, \ldots, 5.
$$

The six columns represent the bin's six **temporal transform components** and must pass through Section 5.4's inverse transform to yield per-block mantissas.

### 5.3 Gain-Adaptive Scalar Quantization (GAQ)

For HEBAP 8–19, baseline bit widths $m$ are

$$
(3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16).
$$

After reading 2-bit `gaqmod`, the decoder reads all per-bin gain codes in bin order before reading the 6D vectors. With gain $G = 2^t$ ($t = 0$ for uncovered HEBAP values):

| `gaqmod` | HEBAPs carrying gain | Shift $t$ |
|---:|---|---|
| 0 | None | 0 |
| 1 | 8–11 | Read 1 bit $v$, set $t = v$ |
| 2 | 8–16 | Read 1 bit $v$, set $t = 2v$ |
| 3 | 8–16 | Unpack 5-bit groups into three base-3 digits $t \in \lbrace 0, 1, 2 \rbrace$ |

All six components of bin $k$ share $t$. Each component first reads a $(w = m - t)$-bit two's-complement integer $q$. When $t > 0$ and $q \ne -2^{w-1}$, it decodes directly to

$$
y = q\thinspace 2^{1 - m}.
$$

Because the denominator remains $2^{m-1}$, removing $t$ bits preserves step size while narrowing the inner range. Values outside the inner range signal an **escape** via the most-negative code $-2^{w-1}$, triggering a second codeword:

| Condition | Signed code $c$ fed to linear correction | Width $v$ |
|---|---|---:|
| $t = 0$ | First word $q$ (most-negative code reserved) | $m$ |
| $t = 1$, first word is escape | Read second word | $m - 1$ |
| $t = 2$, first word is escape | Read second word | $m$ |

For example, when $m = 5, t = 1$, `0111` yields $7/16$ directly, whereas `1000` consumes 4 additional bits (8 bits total), so GAQ mantissas cannot be skipped by fixed per-bin widths.

To derive the slope and offset in [`gaq_coefficients`](../src/eac3_quantization.cpp), let $R = 2^m$. Outer-segment step sizes are

$$
\Delta_G =
\begin{cases}
2 / (R - 1), & G = 1,\\
1 / (R / 2 - 1), & G = 2,\\
3 / \bigl(2(R - 1)\bigr), & G = 4.
\end{cases}
$$

Normalized scalar $x = c\thinspace 2^{1 - v}$ has code spacing $2^{1 - v}$, so matching step $\Delta_G$ requires slope $2^{v - 1}\Delta_G$. Defining slope delta $a$ and offset $b$:

$$
\begin{aligned}
a &= 2^{v - 1}\Delta_G - 1,\\
b &= \begin{cases}
0, & G = 1,\\
1 / G, & G > 1,\ c \ge 0,\\
\Delta_G - 1 / G, & G > 1,\ c < 0.
\end{cases}
\end{aligned}
$$

The extra $\Delta_G$ on the negative branch maps $c = -1$ to $-1/G$, mirroring $c = 0 \mapsto 1/G$. For $G = 1$, excluding the most-negative code yields $R - 1$ symmetric levels.

Letting $\mathcal{Q}(x) = \operatorname{round}(32768x) / 32768$ (halfway rounded away from zero), the implementation quantizes $a$ and $b$ independently:

$$
y = x\bigl(1 + \mathcal{Q}(a)\bigr) + \mathcal{Q}(b).
$$

HEBAP 19 explicitly sets $a = b = 0$ ($y = x$ for both signs) to avoid tiny endpoint slope error at 16-bit precision.

### 5.4 Six-Point Inverse DCT Along the Block Axis

Define the $6 \times 6$ inverse transform matrix $\mathbf{D}$ with block row $b \in \lbrace 0, \ldots, 5 \rbrace$ and temporal-component column $j \in \lbrace 0, \ldots, 5 \rbrace$:

$$
D_{b,j} =
\begin{cases}
1, & j = 0,\\
\sqrt{2}\cos\left(\dfrac{\pi j(2b + 1)}{12}\right), & 1 \le j \le 5.
\end{cases}
$$

Orthogonality gives $\mathbf{D}^{\mathsf{T}}\mathbf{D} = 6\mathbf{I}$; with forward coefficients $\mathbf{y}_k = \mathbf{D}^{\mathsf{T}}\mathbf{m}_k / 6$, the inverse is $\mathbf{m}_k = \mathbf{D}\mathbf{y}_k$ without dividing by 6. Restoring per-block exponents gives

$$
X_b[k] = 2^{-e_b[k]} \sum_{j=0}^{5} D_{b,j} y_{k,j}.
$$

A non-zero $y_{k,0}$ alone replicates an identical mantissa across all six blocks, whereas $y_{k,1}$ varies smoothly across a half-cosine cycle. This transform operates along the **block axis**; each block's 256 bins still undergo Section 8's IMDCT, and HEBAP-0 bins still follow each block's own dither flag.

---

## 6. Coupling Distribution and Stereo Rematrixing

### 6.1 Standard Coupling Amplitude Coordinates

When multiple channels share a similar high-frequency spectral shape, standard coupling transmits one shared spectrum over $D$ bins plus per-channel band coordinates across $C$ channels (replacing $CD$ independent bins with $D$ shared bins and $C$ coordinates, at the expense of per-bin inter-channel detail within each band).

[`coordinate`](../src/eac3_parser.cpp) decodes both coupling and SPX coordinates with mantissa width $p$, 4-bit exponent $e$, mantissa $v$, and 2-bit master coordinate $m$:

$$
C_p(e, v, m) = 2^{-e - 3m}
\begin{cases}
(2^p + v) / 2^{p + 1}, & 0 \le e < 15,\\
v / 2^p, & e = 15.
\end{cases}
$$

For $e < 15$ an implicit leading `1` places the normalized factor in $[1/2, 1)$; for $e = 15$ the implicit bit is dropped to allow exact zero. Incrementing $m$ scales all coordinates of that channel by $1/8$.

For bin $k$ in merged coordinate band $j$ and shared coefficient $U_c[k]$ assigned to channel $c$,

$$
X_c[k] = \sigma_{c,j}\thinspace 8 C_4(e_{c,j}, v_{c,j}, m_c)\thinspace U_c[k],
$$

where $\sigma_{c,j} = -1$ only for a stereo right channel when phase flags are active and band $j$ requests inversion, and $\sigma_{c,j} = 1$ otherwise (e.g., $e = 2, v = 0, m = 0$ yields $8 \times 2^{-2} \times (16/32) = 1$).

The subscript $c$ on $U_c$ reflects an essential distinction: non-zero-bit bins share one exact value, whereas zero-bit bins draw independent dither from each receiving channel's own RNG and dither flag combined with the **coupling channel's exponent**, preventing correlated noise across channels.

### 6.2 Enhanced Coupling Amplitude and Syntax Divergence

Enhanced coupling (ECPL) transmits a 5-bit amplitude code $q \in \lbrace 0, \ldots, 31 \rbrace$. With $\boldsymbol{\lambda} = (1, 27/32, 23/32, 19/32)$,

$$
A(q) =
\begin{cases}
2^{-\lfloor q / 4 \rfloor} \lambda_{q \bmod 4}, & 0 \le q < 31,\\
0, & q = 31.
\end{cases}
$$

Every 4 steps halves amplitude ($A(0) = 1$, $A(4) = 1/2$, $A(5) = 27/64$), and $q = 31$ represents silence; the factor of 8 from standard coupling is absent.

Although ETSI and ATSC share $A(q)$, they disagree on the bit length of per-band side data for every coupled channel after the first across $K$ merged bands:

| Standard path | Extra field bits | Spectral reconstruction |
|---|---:|---|
| [ETSI Annex E.1.2.4](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=121) | $9(K - 1)$ | Skip reserved field; distribute $X_c[k] = A(q_{c,j}) U_c[k]$ |
| [ATSC Annex E §2.3.3, §3.5](https://www.atsc.org/wp-content/uploads/2015/03/A52-2018.pdf#page=182) | $9K$ | Read 6-bit angle and 3-bit chaos per band; rotate in complex domain and project |

Each update shifts the bit cursor by 9 bits between the two standards (for $K = 1$, ETSI skips 0 bits whereas ATSC reads 9). Because CRC validates only raw bytes, callers must select `RawOptions::standard` prior to parsing.

### 6.3 Constructing a Rotatable Complex Spectrum from Three Real Blocks

A single real MDCT bin provides only one projection; arbitrary phase rotation requires its quadrature partner. The ATSC path locally reconstructs a 512-sample time-domain segment from three consecutive blocks and applies an oddly stacked DFT.

Let $\mathcal{S}_L$ denote Section 8's long-block IMDCT and windowing. Zero-padding each block's shared spectrum outside its own coupling interval,

$$
\mathbf{u}_- = \mathcal{S}_L(\mathbf{U}_{b-1}), \qquad
\mathbf{u}_0 = \mathcal{S}_L(\mathbf{U}_b), \qquad
\mathbf{u}_+ = \mathcal{S}_L(\mathbf{U}_{b+1}).
$$

Each 512-sample vector precedes programme gain and the final PCM factor of 2, and uses the long-block kernel even if a receiving channel later synthesizes with dual short blocks. For $0 \le n < 256$,

$$
\begin{aligned}
p[n] &= u_-[256 + n] + u_0[n],\\
p[256 + n] &= u_0[256 + n] + u_+[n].
\end{aligned}
$$

Missing neighboring ECPL blocks for the same substream slot and speaker contribute zero. With the symmetric 512-point KBD window $w[n]$ and $\mathrm{i}^2 = -1$,

$$
Z[k] = \frac{1}{512} \sum_{n=0}^{511}
p[n] w[n] \exp\left(-\mathrm{i}\frac{2\pi}{512}\left(k + \frac{1}{2}\right)n\right).
$$

Factoring the kernel into pre-rotation $\exp(-\mathrm{i}\pi n / 512)$ and a standard negative-exponent 512-point FFT, [`rotate`](../src/eac3_transform.cpp) obtains the complex spectrum aligned to the half-bin MDCT grid.

### 6.4 Angle Interpolation, Decorrelation, and Real Projection

Angles are expressed in units of $\pi$ radians. Raw 6-bit angle $v_j$ and 3-bit chaos $h_j$ decode to

$$
\theta_j = \frac{s_6(v_j)}{32}, \qquad
\chi_j = 10^{-6}\operatorname{round}\left(-10^6 \frac{h_j}{7}\right),
$$

with $\theta_j = \chi_j = 0$ on the first coupled channel (phase reference). When interpolation is disabled or $K = 1$, every bin in band $j$ uses $\theta_j$. Otherwise, band $[\ell_j, u_j)$ has center $t_j = (\ell_j + u_j - 1) / 2$. For bin $k$ between adjacent centers $t_j, t_{j+1}$ with $d = \theta_{j+1} - \theta_j$, wrapping onto the shortest arc modulo 2 gives

$$
\begin{aligned}
\delta &=
\begin{cases}
d - 2, & d > 1,\\
d + 2, & d < -1,\\
d, & -1 \le d \le 1,
\end{cases}\\
\theta(k) &= \theta_j + \delta\thinspace \frac{k - t_j}{t_{j+1} - t_j}.
\end{aligned}
$$

For instance, transitioning from $15/16$ to $-15/16$ wraps $d = -15/8$ to $\delta = 1/8$ so the midpoint passes through $\pi$ rather than 0. Half-bands beyond the first and last centers extrapolate linearly along the first and last segment slopes; amplitude and chaos remain piecewise constant per band.

With channel transient flag $\tau \in \lbrace 0, 1 \rbrace$, steady state ($\tau = 0$) reuses a per-bin random draw $r_k$ initialized once, while transient state ($\tau = 1$) draws one shared $r_{b,j}$ per block and band from Section 4.3's uniform generator:

$$
\begin{aligned}
r &= \begin{cases}
r_k, & \tau = 0,\\
r_{b,j}, & \tau = 1,
\end{cases}\\
a_j &= A(q_j)\bigl(1 + 0.38(1 - \tau)\chi_j\bigr),\\
\phi_k &= \pi\thinspace\operatorname{remainder}\left(\theta(k) + \chi_j r, 2\right).
\end{aligned}
$$

Projecting back onto the long-block cosine basis (time shift $128 + 1/2$) gives

$$
\begin{aligned}
\psi_k &= \frac{2\pi}{512}\left(128 + \frac{1}{2}\right)\left(k + \frac{1}{2}\right),\\
X_c[k] &= -2 a_j \operatorname{Re}\left\lbrace Z[k]\exp\bigl(\mathrm{i}(\phi_k - \psi_k)\bigr)\right\rbrace.
\end{aligned}
$$

Note the resulting normalization scale: for unit amplitude, zero angle, zero chaos, and zero adjacent blocks, let $\mathbf{K}$ be Section 8's long-block cosine matrix and $\mathbf{W} = \operatorname{diag}(\mathbf{w})$. Then $\mathbf{p} = \mathbf{W}\mathbf{K}\mathbf{U}_b$, and combining analysis and projection yields

$$
\mathbf{X}_c = \frac{2}{512} \mathbf{K}^{\mathsf{T}}\mathbf{W}^2\mathbf{K}\mathbf{U}_b.
$$

Because $\mathbf{K}^{\mathsf{T}}\mathbf{W}^2\mathbf{K} = 128\mathbf{I}$ (Section 8.3), the implementation produces $\mathbf{X}_c = \mathbf{U}_b / 2$. Applying the final PCM factor of 2 prematurely when forming $p[n]$ would double the output amplitude.

### 6.5 Stereo Rematrixing

In stereo modes, selected independent bands transmit sum/difference pairs $u = (L + R) / 2$ and $v = (L - R) / 2$, inverted at the decoder by

$$
\begin{bmatrix}
L\\
R
\end{bmatrix}
=
\begin{bmatrix}
1 & 1\\
1 & -1
\end{bmatrix}
\begin{bmatrix}
u\\
v
\end{bmatrix}.
$$

Its square is $2\mathbf{I}$ (the $1/2$ scale resides in the encoder) and $L^2 + R^2 = 2(u^2 + v^2)$. Candidate band boundaries are $(13, 25, 37, 61, 253)$; flagged bands are rematrixed up to $\min(M_L, M_R)$, leaving bins below 13 and single-channel bins untouched. Because ATSC phase projection writes only into the disjoint coupling range, rematrixing executes immediately on independent bins while coupling bins are completed at synthesis time.

---

## 7. Spectral Extension: Copying, Seam Attenuation, and Noise Blending

Spectral Extension (SPX) synthesizes high frequencies from lower-frequency harmonics and texture. Because the source pool may contain decoupled or rematrixed coefficients, SPX reads from the **current channel's already reconstructed spectrum**.

### 7.1 Whole-Band Copying

Using Section 2.2's boundaries, let $[a, b)$ be the source pool and $[b, c)$ the target range, partitioned into target bands $[\ell_j, u_j)$ of width $D_j = u_j - \ell_j$. Initialize the source cursor $p = a$:

1. If $p + D_j > b$, reset $p = a$ before starting band $j$ and mark $\ell_j$ as a seam, preventing unnecessary mid-band wrap-around when the band fits in the pool.
2. Copy $D_j$ consecutive bins from $p$, wrapping $p \to a$ inside the band only if $D_j > b - a$.
3. Retain the updated cursor and compute the unattenuated copied band RMS $R_j$:

$$
R_j = \sqrt{\frac{1}{D_j}\sum_{k=\ell_j}^{u_j - 1} V[k]^2}.
$$

For example, with source pool $[25, 61)$ and target bands $[61, 85)$ and $[85, 109)$, band 0 copies $[25, 49)$, leaving only 12 source bins—too few for band 1's 24 bins—so band 1 resets to 25 and marks bin 85 as a seam.

### 7.2 Five-Point Symmetric Seam Attenuation

Bins flanking a copy seam need not be contiguous in the source spectrum, risking spectral discontinuities. [`extend`](../src/eac3_transform.cpp) applies a symmetric 5-tap attenuation kernel centered at the first target band start and every marked seam $k_0$. For 5-bit attenuation code $q$ and offsets $i \in \lbrace -2, -1, 0, 1, 2 \rbrace$:

$$
\begin{aligned}
a_q[i] &= 10^{-9}\operatorname{round}\left(10^9\thinspace 2^{-(q + 1)(3 - \lvert i \rvert) / 15}\right),\\
V[k_0 + i] &\leftarrow a_q[i] V[k_0 + i].
\end{aligned}
$$

At $q = 14$, the five weights are $(1/2, 1/4, 1/8, 1/4, 1/2)$. At the first seam $k_0 = b$, the two left taps reach into the original low-frequency spectrum. All bands are therefore copied and their RMS values $R_j$ computed *before* seam attenuation is applied, preventing attenuated low-band bins from being recopied or altering noise-level references.

### 7.3 Power-Based Noise Blending

Given `spxblnd` code $h$, the noise power fraction for target band $j$ is

$$
\rho_j = \operatorname{clip}_{[0, 1]}\left(\frac{\ell_j + u_j}{2c} - \frac{h}{32}\right).
$$

Note that $(\ell_j + u_j)/2$ is the midpoint of the band's **edges**, differing by half a bin from Section 6.4's discrete-bin midpoint $(\ell_j + u_j - 1)/2$ (for band 0 above with $h = 16$, $\rho_0 = 73/109 - 1/2 = 37/218$).

Let $\widetilde{V}[k]$ denote seam-attenuated copied bins and $G_j = 32 C_2(e_j, v_j, m)$ the band gain. With Section 4.3's zero-mean random variable $U_k$ of variance $1/3$,

$$
X[k] = G_j\left(\sqrt{1 - \rho_j}\thinspace \widetilde{V}[k] + \sqrt{3\rho_j}\thinspace R_j U_k\right).
$$

Square-root amplitude weights correspond to linear power blending. Conditioning on the copied spectrum,

$$
\frac{1}{D_j}\sum_{k=\ell_j}^{u_j - 1} \mathbb{E}\left[X[k]^2\right]
= G_j^2\left(\frac{1 - \rho_j}{D_j}\sum_{k=\ell_j}^{u_j - 1} \widetilde{V}[k]^2 + \rho_j R_j^2\right).
$$

Without seam attenuation, the right-hand side equals $G_j^2 R_j^2$ identically: varying $\rho_j$ trades tonal detail for randomness without changing expected band power. With seam attenuation active, copied energy drops near seams while the noise term remains scaled by the pre-attenuation $R_j$.

---

## 8. From 256 Coefficients to a 512-Sample Windowed Waveform

### 8.1 Unified Cosine Kernel for Long and Dual-Short Blocks

Each channel now holds a real spectrum $\mathbf{X}_b \in \mathbb{R}^{256}$. The inverse modified discrete cosine transform (IMDCT) maps $M$ coefficients to $2M$ time-domain values with phase shift $d$:

$$
\begin{aligned}
K_{M,d}[n, k] &= -\cos\left[\frac{\pi}{M}\left(n + \frac{1}{2} + d\right)\left(k + \frac{1}{2}\right)\right],\\
v[n] &= \sum_{k=0}^{M-1} K_{M,d}[n, k] X[k], \qquad 0 \le n < 2M.
\end{aligned}
$$

Bin $k$'s center frequency is $f_k = (k + 1/2) F_s / (2M)$—giving 93.75 Hz spacing for long blocks and 187.5 Hz spacing for dual short blocks at 48 kHz:

| Block type | Input coefficients | $(M, d)$ | Target slice in 512-sample buffer |
|---|---|---|---|
| Long block | $X[k]$ | $(256, 128)$ | $[0, 512)$ |
| Dual-short first half | $X[2k]$ | $(128, 0)$ | $[0, 256)$ |
| Dual-short second half | $X[2k + 1]$ | $(128, 128)$ | $[256, 512)$ |

Even and odd bins of a switched block share the same short-block frequencies across the first and second half-windows, concatenated before applying the shared 512-point window. Using $d = 64$ for both halves would break endpoint symmetry and destroy aliasing cancellation with adjacent blocks.

LFE always uses a long block with at most bins $0, \ldots, 6$ non-zero; zero-padding the remaining bins reuses the full-band long kernel at the common sample rate. Playback LFE gain calibration is outside this transform.

### 8.2 DCT-IV Reduction to a Half-Length Complex FFT

Define the unnormalized type-IV discrete cosine transform (DCT-IV):

$$
D[t] = \sum_{k=0}^{M-1} X[k]\cos\left(\frac{\pi}{M}\left(t + \frac{1}{2}\right)\left(k + \frac{1}{2}\right)\right), \qquad 0 \le t < M.
$$

Extending $t \in \mathbb{Z}$, cosine symmetry and half-integer frequencies yield

$$
D[-1 - t] = D[t], \qquad D[2M - 1 - t] = -D[t], \qquad D[t + 2M] = -D[t].
$$

With $t = n + d \in [0, 3M)$ for all three $(M, d)$ pairs in Section 8.1, $v[n]$ is recovered completely from the $M$ values of $D[t]$:

$$
v[n] =
\begin{cases}
-D[t], & 0 \le t < M,\\
D[2M - 1 - t], & M \le t < 2M,\\
D[t - 2M], & 2M \le t < 3M.
\end{cases}
$$

[`inverse`](../src/eac3_transform.cpp) packs the $M$ real coefficients into $H = M / 2$ complex numbers using twiddle $\omega_j = \exp(\mathrm{i}\pi(j + 1/8) / M)$, placing forward even bins in the imaginary part and reversed odd bins in the real part:

$$
\begin{aligned}
Z_j &= \bigl(X[M - 1 - 2j] + \mathrm{i} X[2j]\bigr)\omega_j,\\
Y_\ell &= \omega_\ell \sum_{j=0}^{H-1} Z_j \exp\left(\mathrm{i}\frac{2\pi j\ell}{H}\right),\\
D[2\ell] &= \operatorname{Im} Y_\ell,\\
D[M - 1 - 2\ell] &= -\operatorname{Re} Y_\ell.
\end{aligned}
$$

The combined phase of pre-rotation, positive-exponent FFT, and post-rotation evaluates to

$$
\begin{aligned}
\theta_{j,\ell}
&= \frac{\pi}{M}\left(j + \frac{1}{8}\right)
 + \frac{2\pi j\ell}{H}
 + \frac{\pi}{M}\left(\ell + \frac{1}{8}\right)\\
&= \frac{\pi}{M}\left(2j + \frac{1}{2}\right)\left(2\ell + \frac{1}{2}\right),
\end{aligned}
$$

matching the even-bin cosine phase for $D[2\ell]$, while the odd-bin partner $M - 1 - 2j$ satisfies $\cos\left((2\ell + 1/2)\pi - \theta_{j,\ell}\right) = \sin\theta_{j,\ell}$. Their sum $X[2j]\cos\theta_{j,\ell} + X[M - 1 - 2j]\sin\theta_{j,\ell}$ is precisely $\operatorname{Im} Y_\ell$, and reversing the output index recovers $-\operatorname{Re} Y_\ell$. A long block therefore requires one 128-point complex FFT and a dual-short block two 64-point complex FFTs (positive exponent, unnormalized, unlike Section 6.3's negative-exponent analysis FFT).

### 8.3 KBD Window and Princen–Bradley Power Complementarity

Long and dual-short blocks share the Kaiser–Bessel derived (KBD) window. [`window`](../src/eac3_transform.cpp) evaluates 257 samples of a symmetric Kaiser kernel via the zero-order modified Bessel function $I_0(x)$:

$$
\begin{aligned}
I_0(x) &= \sum_{r=0}^{\infty} \frac{(x^2 / 4)^r}{(r!)^2},\\
p_j &= I_0\left(5\pi\sqrt{1 - \left(\frac{j - 128}{128}\right)^2}\right), \quad 0 \le j \le 256,
\end{aligned}
$$

iterating from term 1 by factor $x^2 / (4r^2)$ until the relative increment falls below $10^{-17}$. Normalized cumulative sums give the symmetric 512-point window:

$$
w[n] = w[511 - n] = \sqrt{\frac{\sum_{j=0}^{n} p_j}{\sum_{j=0}^{256} p_j}}, \qquad 0 \le n < 256.
$$

Because $p_j = p_{256 - j}$, the prefix sum over $0 \ldots 255 - n$ equals the suffix sum over $n + 1 \ldots 256$, yielding exact squared complementarity:

$$
w[n]^2 + w[256 + n]^2 = w[n]^2 + w[255 - n]^2 = 1.
$$

[`synthesis`](../src/eac3_transform.cpp) outputs $u_b[n] = w[n] v_b[n]$; squares sum to 1 because analysis and synthesis each apply the window once.

This identity also yields Section 6.4's normalization constant. For $\mathbf{K} = \mathbf{K}_{256,128}$, row $n$ equals minus row $255 - n$ in the first half, while row $256 + n$ equals row $511 - n$ in the second half. Each mirror pair contributes identical outer products whose combined window weight drops from 2 to $w[n]^2 + w[255 - n]^2 = 1$. Combined with $\mathbf{K}^{\mathsf{T}}\mathbf{K} = 256\mathbf{I}$,

$$
\mathbf{K}^{\mathsf{T}}\mathbf{W}^2\mathbf{K} = \tfrac{1}{2}\mathbf{K}^{\mathsf{T}}\mathbf{K} = 128\mathbf{I}.
$$

### 8.4 Overlap-Add and Time-Domain Aliasing Cancellation (TDAC)

Representing 512 time samples by 256 coefficients introduces a time-reversed aliasing mirror in any single block; overlapping consecutive blocks cancels these mirrors with opposite signs.

Let $\mathbf{J}$ be the 256-dimensional reversal matrix ($(\mathbf{J}\mathbf{x})[n] = x[255 - n]$) and partition $\mathbf{K}_{256,128}$ row-wise into halves $\mathbf{K}_0, \mathbf{K}_1 \in \mathbb{R}^{256 \times 256}$. Product-to-sum identities give

$$
\begin{aligned}
\frac{2}{256}\mathbf{K}_0\mathbf{K}_0^{\mathsf{T}} &= \mathbf{I} - \mathbf{J},\\
\frac{2}{256}\mathbf{K}_1\mathbf{K}_1^{\mathsf{T}} &= \mathbf{I} + \mathbf{J},\\
\mathbf{K}_0\mathbf{K}_1^{\mathsf{T}} &= \mathbf{0}.
\end{aligned}
$$

The dual-short kernels $\mathbf{K}_ {128,0}$ and $\mathbf{K}_ {128,128}$ satisfy the exact same identities with prefactor $2/128$ over disjoint coefficient sets, so aliasing signs remain invariant across long/short transitions.

For an unquantized unit-gain signal analyzed by $\mathbf{K}^{\mathsf{T}} / M$ after windowing, let $x_n$ be sample $n$ of the 256-sample overlap, $\bar{n} = 255 - n$, $a = w[n]$, and $b = w[256 + n]$. Including the synthesis factor of 2, the current head and previous tail contribute

$$
\begin{aligned}
y_{\mathrm{head}}[n] &= a^2 x_n - ab\thinspace x_{\bar{n}},\\
y_{\mathrm{tail}}[n] &= b^2 x_n + ab\thinspace x_{\bar{n}}.
\end{aligned}
$$

Summing eliminates $\pm ab\thinspace x_{\bar{n}}$ and yields $(a^2 + b^2)x_n = x_n$, explaining why each block delivers 256 samples while retaining 256 samples for the next block. Real bitstreams add quantization error and lack a predecessor on block 0; the identity characterizes the transform and window pair itself.

---

## 9. Dialogue Normalization, Dynamic Range Control, and Overlap-Add

### 9.1 Dialogue Reference Level

`dialnorm` specifies nominal dialogue level in dBFS relative to digital full scale. With field value $d$ (0 interpreted as 31) and target level $T$ dBFS, the linear dialogue gain is

$$
G_{\mathrm{dial}} =
\begin{cases}
1, & T = 0,\\
10^{(T + d) / 20}, & -31 \le T \le -1.
\end{cases}
$$

$T = 0$ bypasses dialogue normalization. `RawOptions` defaults to $T = -31$ dBFS, whereas the file adapter `DecodeRequest` defaults to 0 (e.g., for $d = 27$, streaming defaults apply $-4\thinspace\mathrm{dB} \approx 0.630957$, while the file adapter preserves unity level).

### 9.2 Exponent-and-Fraction Scaling of Dynamic Control Words

The 8-bit word `dynrng` adjusts block dynamic range, while `compr` provides frame-wide gain in heavy-compression mode. Given signed integer $u$ and fractional bit width $q$, Euclidean division with non-negative remainder yields

$$
s = \left\lfloor u / 2^q \right\rfloor, \qquad
v = u - s 2^q, \qquad
g(u, q) = 2^s\left(1 + \frac{v}{2^q}\right).
$$

Normal DRC uses $q = 5$. Given raw byte $w_b$ and scale $\alpha \in [0, 1]$ (`drc_scale`), the implementation rounds half-to-even:

$$
u_b = \operatorname{roundEven}\left(\alpha\thinspace s_8(w_b)\right).
$$

At $\alpha = 1$, `0x20` gives gain 2 and `0xE0` gives $1/2$; at $\alpha = 1/2$, `0x20` scales to `0x10`, giving $1 + 16/32 = 1.5$ rather than $\sqrt{2}$ because the fractional mantissa is linearly spaced.

`dynrng` defaults to 0 before its first occurrence in a frame and persists across blocks when omitted. Heavy compression uses $q = 4$ and unscaled `compr` whenever `compr` is present (an explicit `compr = 0` yields unity; only absence falls back to `dynrng`):

$$
G_b = G_{\mathrm{dial}}
\begin{cases}
g(s_8(\mathrm{compr}), 4), & \text{heavy compression enabled and }\mathrm{compr}\text{ present},\\
g(u_b, 5), & \text{otherwise}.
\end{cases}
$$

The [synthesizer](../src/eac3_render.cpp) always reads `dialnorm` from the selected programme's independent substream. Full extended playback takes DRC from the last associated dependent substream; core-only output or a damaged last dependent substream falls back to the independent substream; a damaged independent substream forces unity gain. Dual mono maintains two independent control sets, with channel 2 using the second set.

### 9.3 Gain Placement Within Overlap-Add

For a fixed `(slot, speaker)`, let $h_b[n]$ be the 256-sample tail entering block $b$, and let $u_b$ be Section 8's windowed (pre-gain) output. The synthesizer updates as

$$
\begin{aligned}
h_0[n] &= 0,\\
y_b[n] &= 2\bigl(h_b[n] + G_b u_b[n]\bigr),\\
h_{b+1}[n] &= G_b u_b[256 + n], \qquad 0 \le n < 256.
\end{aligned}
$$

The factor of 2 applies only to delivered samples. Because $h_b$ already carries $G_{b-1}$, continuous playback expands to

$$
y_b[n] = 2\bigl(G_{b-1} u_{b-1}[256 + n] + G_b u_b[n]\bigr).
$$

Multiplying by $G_b$ *after* summing unscaled halves would introduce error $2(G_b - G_{b-1}) u_{b-1}[256 + n]$ across all 256 overlap samples. Substituting both gains into Section 8.4's ideal model (with $a = w[n]$, $b_{\mathrm{w}} = w[256 + n]$) gives

$$
y_b[n] = (G_b a^2 + G_{b-1} b_{\mathrm{w}}^2) x_n + (G_{b-1} - G_b) a b_{\mathrm{w}} x_{\bar{n}},
$$

blending gains smoothly along $w^2$ with a residual aliasing term that vanishes whenever $G_b = G_{b-1}$.

Outputs retain floating-point headroom by default; only when `clip` is explicitly enabled is $y_b[n]$ clamped to $[-1, 1]$ after overlap-add and before transient repair, leaving the stored tail $h_{b+1}$ unclipped.

---

## 10. Transient Pre-Noise Processing and Cross-Frame State

### 10.1 Deriving Repair and Reference Intervals

Transform quantization noise spreads across the entire synthesis window, causing audible pre-echo in quiet regions preceding a sharp transient. Transient pre-noise (TPN) processing replaces a segment prior to the transient with an earlier reference segment using smooth crossfades.

For a timeslice starting at sample $P$, location code $q$ (in 4-sample steps), and length code $\ell$ (in samples), the transient instant $T$, enclosing block start $t_0$, and pre-transient span $p$ from the previous block start are

$$
\begin{aligned}
T &= P + 4q,\\
t_0 &= P + 256\left\lfloor \frac{4q}{256} \right\rfloor,\\
p &= T - (t_0 - 256) = 256 + (4q \bmod 256).
\end{aligned}
$$

[`History::schedule`](../src/eac3_render.cpp) converts the event into repair interval $[A, T)$ and equal-length reference interval $[S, S + D)$:

$$
\begin{aligned}
A &= T - (p + \ell + 256) = t_0 - 512 - \ell,\\
S &= T - (512 + 2p),\\
D &= T - A = p + \ell + 256,\\
\lambda &= A - S = 256 + p - \ell.
\end{aligned}
$$

Every sample $A + i$ ($0 \le i < D$) looks back by constant lag $\lambda$ to $S + i$. Events crossing a timeslice end are queued on the continuous sample clock. For example, $P = 0, q = 400, \ell = 64$ yields $T = 1600$, $t_0 = 1536$, $p = 320$, repair interval $[960, 1600)$, and reference interval $[448, 1088)$ ($\lambda = 512$); the trailing 64 samples fall into the start of the second 1536-sample timeslice.

### 10.2 Fade-In, Replacement, and Fade-Out

Let $y[t]$ be the unrepaired time-domain sample and define the half-Hann ramp

$$
f_N(i) = \sin^2\left(\frac{\pi(i + 1)}{2(N + 1)}\right), \qquad 0 \le i < N.
$$

The repair blends into the reference over the first 256 samples, copies verbatim in the middle, and fades back over the last 128 samples:

$$
\begin{aligned}
\alpha_i &= \begin{cases}
f_{256}(i), & 0 \le i < 256,\\
1, & 256 \le i < D - 128,\\
1 - f_{128}(i - D + 128), & D - 128 \le i < D,
\end{cases}\\
y'[A + i] &= (1 - \alpha_i) y[A + i] + \alpha_i\thinspace y[A + i - \lambda].
\end{aligned}
$$

Weights sum to 1, preserving DC inputs. Because repair and reference intervals can overlap (as above), the implementation always writes raw $y[t]$ into a 1024-sample ring buffer *before* reading history, delivering only $y'[t]$ to output so repaired samples never feed back into subsequent references.

Since $p \le 508$, lag $\lambda \le 764$ samples. Events with $A < P$, reference starts predating available channel history, or overlap with the tail of the event queue are skipped with a warning while keeping the sample clock intact.

### 10.3 State Persistence Across Block and Frame Boundaries

| State | Key / Scope | Reset or update boundary |
|---|---|---|
| Base-3, base-5, base-11 remainders | Per BAP within current block | Cleared every block; preserved across channels |
| Exponents, coupling coordinates, band structure, DRC words | Coding channels in current syncframe | Updated or reused by flags; rebuilt each frame |
| AHT 6-row dequantized matrix | Per bin in current six-block frame | Generated in block 0; consumed rows 1–5 |
| Mantissa dither RNG | Programme, substream slot, speaker | Committed only after a valid frame parse |
| 256-sample tail, ECPL neighbor block, SPX & phase RNGs | Active `(substream slot, speaker)` | Retained across blocks/frames; released when speaker disappears |
| TPN event queue & raw history ring | Speaker and sample clock | Scheduled across blocks/frames; expired events popped |

When a timeslice's final block uses ATSC ECPL, phase projection requires the next timeslice's first windowed shared block. `RawDecoder` buffers the current timeslice until the next arrives (matching by slot and speaker), zero-padding if the channel disappears, sample rate changes, resynchronization occurs, or EOF is reached. Lookahead delays delivery timing only and never alters $P_f$.

### 10.4 Known-Length Corruption and Loss of Sync

At a known frame boundary, if header parsing recovers sample rate, block count, and frame length but CRC or syntax validation fails, the frame's spectrum is concealed as zero. For corruption starting at block $b$, the first affected block still outputs $2h_b[n]$ and zeroes the new tail, preserving the prior valid tail without propagating corrupted mantissas. Corrupted frames do not commit dither RNG state and clear pending TPN events for affected channels.

If synchronization is lost, skipped bytes cannot determine lost sample counts. `RawDecoder` searches for the next intact, CRC-verified independent programme start, resetting tails and RNG histories on resync or sample-rate change; callers knowing the post-gap PTS may call `reset(pts)`. In contrast, the standalone [`FrameReader`](../include/dekophony/eac3_reader.h) reports header errors directly so metadata scanning never silently shifts timeslice numbering.

---

## 11. End-to-End Worked Example: From a 5-Bit Group Code to Cross-Frame PCM

Construct two consecutive single-block E-AC-3 syncframes (long block, no coupling, SPX, AHT, or LFE). Frame 0 has exactly two non-zero spectral bins; frame 1 has an all-zero spectrum. This example traces bit parsing, integer bit allocation, grouped dequantization, and cross-frame overlap-add to show why frame 1 still emits non-zero audio.

### 11.1 Bitstream Parameters and Mantissa Start Bit

Both frames are 48 kHz, independent substream 0, mono C, `frmsiz = 31` (64 bytes each), `dialnorm = 31`, target level $-31$ dBFS, with DRC and dithering disabled. Bit allocation uses default parameters, coarse SNR offset 7, and fine offset 0.

Setting `chbwcod = 0` gives active bins $[0, 73)$. Initial exponent is 8 under D15, followed by twenty-four 7-bit words equal to $62 = 2 \times 25 + 2 \times 5 + 2$ (all-zero deltas). All 73 exponents equal 8, consuming

$$
4 + 7\left\lceil \frac{73 - 1}{3} \right\rceil = 172\ \text{bits}.
$$

Bit positions from the syncword are:

| Bit interval | Syntax content | Bits |
|---|---|---:|
| $[0, 45)$ | Syncword, stream type, substream ID, frame size, sample rate, blocks, `acmod`, `bsid` | 45 |
| $[45, 55)$ | `dialnorm` and compression, mix, info, sync, and extended-BSI flags | 10 |
| $[55, 65)$ | SNR strategy and frame tool flags (enabling per-channel dither flags) | 10 |
| $[65, 68)$ | D15 strategy and converted-exponent-strategy presence bit | 3 |
| $[68, 78)$ | 6-bit coarse SNR offset and 4-bit fine SNR offset | 10 |
| $[78, 81)$ | Channel dither off, no new `dynrng`, no SPX | 3 |
| $[81, 87)$ | `chbwcod` | 6 |
| $[87, 259)$ | 4-bit initial exponent and twenty-four 7-bit differential words | 172 |
| $[259, 262)$ | 2-bit gain range and converted-SNR-offset presence bit | 3 |

Mantissas therefore start at bit 262; their end bit follows from Section 3's integer bit allocation.

### 11.2 Per-Band Bit Allocation Across 73 Bins

Every bin has power code $P = 3072 - 128 \times 8 = 2048$. The first 28 bands are single-bin with equal adjacent power, so $D_j = 0$. Band 0 has fast leak $2048 - 640 = 1408$ and slow leak $2048 - 1240 = 808$, with fast leak dominating throughout. Given 48 kHz band-0 hearing threshold 1232:

$$
\begin{aligned}
M_0 &= \max\bigl(1232,\ 1408 + (2304 - 2048) / 4\bigr) = 1472,\\
O &= 64(7 - 15) = -512,\\
V_0 &= 1472 + 512 + 2048 = 4032,\\
Q_0 &= (4032 \mathbin{\mathrm{AND}} \mathtt{0x1FE0}) - 2048 = 1984,\\
i_0 &= (2048 - 1984) / 32 = 2.
\end{aligned}
$$

Address 2 falls in BAP interval $[1, 6)$, selecting BAP 1. Wider higher bands sum multiple 2048 bins via Section 3.1's lookup addition (2149 for 3-bin bands, 2213 for 6-bin bands):

| Bin interval | Band index | $B_j$ | $A_j$ | $M_j$ | $Q_j$ | Address | BAP |
|---|---|---:|---:|---:|---:|---:|---:|
| $[0, 28)$ | 0–27 | 2048 | 1408 | 1472 | 1984 | 2 | 1 |
| $[28, 49)$ | 28–34 | 2149 | 1509 | 1547 | 2048 | 0 | 0 |
| $[49, 73)$ | 35–38 | 2213 | 1573 | 1595 | 2080 | 0 | 0 |

Although every bin has the same exponent, wider bands accumulate higher total power and raise the masking threshold, leaving only bins $0 \ldots 27$ with mantissas. Packing three 3-level digits per 5-bit word consumes $5\lceil 28 / 3 \rceil = 50$ bits (the final word uses one digit and discards two), spanning $[262, 312)$.

### 11.3 Recovering Two Non-Zero Coefficients from One 5-Bit Word

Frame 0 sets the first 5-bit word to `10101` (decimal 21):

$$
21 = 2 \times 3^2 + 1 \times 3 + 0, \qquad (v_0, v_1, v_2) = (2, 1, 0),
$$

$$
(m_0, m_1, m_2) = \left(\frac{2}{3}, 0, -\frac{2}{3}\right).
$$

The remaining nine words equal 13 (base-3 $(1, 1, 1)$, all zero), and BAP-0 bins stay zero with dithering off. Scaling by $2^{-8}$ leaves exactly two non-zero bins in block 0:

$$
X_0[0] = \frac{1}{384}, \qquad X_0[2] = -\frac{1}{384}.
$$

Frame 1 replaces the first word with 13, giving $\mathbf{X}_1 = \mathbf{0}$. Both frames share identical bit allocation and mantissa bit ranges, differing only in the first 5-bit codeword and updated CRC.

### 11.4 Inverse Transform, Windowing, and Cross-Frame Output Samples

With $\theta_n = \pi(n + 128.5) / 512$, substituting into the long-block cosine kernel gives

$$
v_0[n] = \frac{\cos(5\theta_n) - \cos(\theta_n)}{384}, \qquad 0 \le n < 512.
$$

With zero initial tail, $\mathbf{X}_1 = \mathbf{0}$, and unity gain on both blocks, overlap-add delivers frame 0's complete 512-sample windowed response across the two frames:

$$
\begin{aligned}
y_0[n] &= 2 w[n] v_0[n],\\
y_1[n] &= 2 w[256 + n] v_0[256 + n], \qquad 0 \le n < 256.
\end{aligned}
$$

At sample 0, $w[0] \approx 0.0001359922$ and $v_0[0] \approx -0.0036487271$, giving $2 w[0] v_0[0] \approx -9.92397 \times 10^{-7}$. Key samples across the frame boundary:

| Absolute sample | Source | PCM amplitude |
|---:|---|---:|
| 0 | Start of frame 0 rising window | $-9.9239701 \times 10^{-7}$ |
| 127 | Frame 0 first half-window | $4.4910829 \times 10^{-5}$ |
| 128 | Frame 0 first half-window | $-4.5473708 \times 10^{-5}$ |
| 255 | Final sample delivered by frame 0 | $7.2974542 \times 10^{-3}$ |
| 256 | First stored tail sample read in frame 1 (after $\times 2$) | $7.4330357 \times 10^{-3}$ |
| 511 | End of frame 0 falling window | $1.0108350 \times 10^{-6}$ |

All 256 samples emitted by frame 1 originate from frame 0's retained window tail; only at the end of frame 1 does the stored tail return to zero. Resetting state on every syncword would erase the entire falling half-window from sample 256 onward.

---

## 12. Discrete Channel Output and the JOC Time Base

### 12.1 Position-Based Routing and Interleaving

For block $b$, speaker position $s$, and substream slot $i$, let $y'_{i,s,b}[n]$ be the time-domain waveform after Section 10's transient repair. Routing initializes $\pi(s) = 0$ for all positions in the independent substream, then scans dependent substreams in bitstream order: dependent substream $d$ declaring position $s$ sets $\pi(s) = d + 1$, adding new positions and replacing existing ones.

If two dependent substreams claim the same position, total routed speakers exceed 16, or syncframe corruption prevents resolving speaker positions, routing falls back to the independent substream (`core_only` forces the same behavior). Each speaker outputs at most one waveform.

Sorting active positions $s_0, \ldots, s_{C-1}$ by the `Speaker` enum order, the streaming API writes interleaved `double` samples:

$$
\begin{aligned}
i_{\mathrm{pcm}} &= (256b + n) C + c,\\
\mathrm{PCM}[i_{\mathrm{pcm}}] &= y'_{\pi(s_c), s_c, b}[n].
\end{aligned}
$$

For example, an independent 5.1 stream (`acmod = 7`, `lfeon = 1`) arrives in order L, C, R, Ls, Rs, LFE and maps to output order L, R, C, LFE, Ls, Rs via zero-based permutation $(0, 2, 1, 5, 3, 4)$. When a dependent stream adds Lrs, Rrs, that pair inserts between LFE and Ls; channel count alone cannot distinguish rear surrounds from height channels.

### 12.2 Constraints of the Fixed-Frame Adapter

The [file adapter](../src/file_input.cpp) converts streaming output into [`CorePcmFrame`](../../../include/dekophony/core_pcm.h) for fixed-frame JOC reconstruction, requiring $F_s = 48000\thinspace\mathrm{Hz}$, $B = 6$, and exact speaker-label verification:

| Layout | Interleaved PCM column order |
|---|---|
| 5.1 | L, R, C, LFE, Ls, Rs |
| Rear 7.1 | L, R, C, LFE, Lrs, Rrs, Ls, Rs |
| Front height 5.1.2 | L, R, C, LFE, Ls, Rs, Vhl, Vhr |
| Top 5.1.2 | L, R, C, LFE, Ls, Rs, Lts, Rts |

File tasks start at coded sample 0: frame $f$ satisfies `pts_samples` $= 1536f$ and carries $1536C$ interleaved `float32` samples. Requesting 5.1 decodes only the independent substream; extended layouts recover dependent positions. Any sample-rate, block-count, or position mismatch returns a layout or timing error without resampling, stitching short frames, or guessing channel maps.

### 12.3 Handoff from Compressed Syncframes to Object Reconstruction

Container timestamps, coded sample indices, and waveform processing latency represent three distinct concepts. Container demuxers track packet positions on the media timeline; the decoder advances its coded clock by exactly $256B$ new samples per timeslice; filterbank and overlap latency are compensated downstream.

For instance, an MP4 packet may carry a full six-block frame whose sample table assigns only 896 ticks of presentation duration to the final packet. The demux packet interface retains that duration while the file task still passes all 1536 coded samples and the matching syncframe group downstream; truncating IMDCT output to presentation duration would cut off the shared time span of trailing blocks and metadata.

The [JOC Rebuilder](../../joc_rebuilder/docs/joc-rebuilder-math.en.md) extracts matrix parameters and object metadata from the exact same syncframe group. For coded sample $1536f + 256b + n$, core waveforms come from block $b$ of frame $f$ and compressed payloads come from timeslice $f$'s syncframes; full-band channels act as object-reconstruction carriers while LFE follows its dedicated path. The decoding layer thus delivers multichannel waveforms with unambiguous speaker identities, amplitude scaling, and coded sample timing to downstream object estimation and spatial rendering.
