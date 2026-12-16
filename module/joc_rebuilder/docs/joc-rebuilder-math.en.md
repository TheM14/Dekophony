# JOC Rebuilder mathematics

[Full derivation in Chinese](joc-rebuilder-math.md) · [Interface](joc-rebuilder.md) · [Signal chain](../../../docs/math.en.md)

Joint Object Coding represents several object waveforms by a multichannel mix and time-varying coefficients. The rebuilder estimates the objects by taking different combinations of the mix in different frequency bands. The separate scene description tells a renderer where those objects belong. No speaker layout enters the reconstruction.

## 1. Inputs and clocks

The [decoder](../../eac3_decoder/docs/eac3-decoder.md) supplies 48 kHz interleaved PCM. This path consumes six 256-sample blocks per channel per audio frame, including any dependent substream covering the same time. The frame's first sample is $1536f$ for frame index $f$ starting at zero. ID14 supplies the matrix parameters and input gain. ID11 supplies the scene and its timing. Here we follow a valid frame through the [frame kernel](../src/reconstruction_kernel.cpp). Sections 10 and 12 of the full derivation cover recovery states and departures from the printed pseudocode.


| Symbol | Meaning |
|---|---|
| $c=0,\ldots,N-1$ | $N=5$ or $7$, L, R, C, Ls, Rs and the optional extra pair |
| $o=0\ldots14$ | 15 full-band slots |
| $b=0\ldots63$ | complex QMF subbands |
| $t=0\ldots23$ | 24 slots per frame, each advancing by 64 samples |
| $p(b)$ | parameter band containing QMF subband $b$ for the current object and frame |
| $s=24f+t$ | global slot index |
| $X_{c,b,s}$ | complex analysis filter output for a core channel |
| $M_{o,c,b,t}$ | object-matrix coefficient |
| $Z_{o,b,s}$ | inverse-QMF input for an object |
| $p_{o+1}[n]$ | time-domain object PCM at sample $n$ |

The number of samples in one frame is

$$
N_f=1536=24\times64.
$$

## 2. JOC matrix parameters

For every object and data point, the quantized matrix `joc_mix_mtx_q` is defined on $N_q$ quantization levels. The `b_joc_sparse` flag selects one of two differential syntaxes. Dense coding sends one MTX difference per core channel, while sparse sends one active channel plus one coefficient difference per parameter band.

### 2.1 Dense differential reconstruction

Let `quant_idx` be $q_i \in \lbrace 0, 1 \rbrace$. The number of quantization levels is

$$
N_q=
\begin{cases}
96, & q_i=0,\\
192, & q_i=1.
\end{cases}
$$

The center offset is

$$
O_q=\frac{N_q}{2}.
$$

For object $o$, data point $d$, core channel $c$, and parameter band $p$, the coded difference $\Delta_{o,d,c,p}$ reconstructs to

$$
Q_{o,d,c,0}=
\left(O_q+\Delta_{o,d,c,0}\right)\bmod N_q,
$$

$$
Q_{o,d,c,p}=
\left(Q_{o,d,c,p-1}+\Delta_{o,d,c,p}\right)\bmod N_q,
\qquad p>0.
$$

### 2.2 Sparse differential reconstruction

Let $I_{o,d,p}$ be the `joc_channel_idx` symbol (IDX), $V_{o,d,p}$ the `joc_vec` symbol (VEC), and $N_c\in\lbrace5,7\rbrace$ the number of core channels ($N_c=N$). Each band selects a single active channel.

$$
A_{o,d,p}=
\begin{cases}
I_{o,d,0}, & p=0,\\
\left(A_{o,d,p-1}+I_{o,d,p}\right)\bmod N_c, & p>0,
\end{cases}
$$

where $I_{o,d,0}$ is a 3-bit absolute channel index and every later IDX symbol is an increment relative to the previous **active channel**. The coefficient is a single accumulator running across parameter bands.

$$
\kappa_{o,d,-1}=O^{(s)}_q,\qquad
\kappa_{o,d,p}=
\left(\kappa_{o,d,p-1}+V_{o,d,p}\right)\bmod N_q,
$$

where the sparse starting point exceeds the dense center offset by two coarse or four fine quantization levels.

$$
O^{(s)}_q=
\begin{cases}
50, & q_i=0,\\
100, & q_i=1.
\end{cases}
$$

The accumulator is **not** reset when the active channel changes. The complete matrix is

$$
Q_{o,d,c,p}=
\begin{cases}
\kappa_{o,d,p}, & c=A_{o,d,p},\\
\dfrac{N_q}{2}, & c\neq A_{o,d,p}.
\end{cases}
$$

Non-active entries take $N_q/2$, which dequantizes to exactly 0.

### 2.3 Dequantization

The dequantized matrix coefficient is

$$
D_{o,d,c,p}=
\left(Q_{o,d,c,p}-\frac{N_q}{2}\right)
\frac{820}{4096(1+q_i)}.
$$

The effective denominator is therefore 4096 in coarse mode and 8192 in fine mode.

For example, in coarse mode the sparse accumulator starts at 50. A first difference of 1 makes the active entry 51, giving $(51-48)820/4096=0.6005859375$. Inactive entries take the zero level 48. Using 50 for those entries would give each a weight of 0.400390625. The constants serve different purposes.

### 2.4 JOC clipgain

The implementation uses the following frame target for the 3-bit exponent $x$ and 5-bit fraction $y$. [Section 3 of the reconstruction guide](joc-rebuilder-math.md) compares this with the printed formula.

$$
G_{\mathrm{clip}}=
2^{x-4}\left(1+\frac{y}{32}\right).
$$

Write $g_f=G_{\mathrm{clip}}$ for this frame's target. With frame-local sample number $m=0,\ldots,1535$ the ramp is

$$
G[1536f+m]=g_{f-1}+\min(m/256,1)(g_f-g_{f-1}).
$$

A valid first frame after reset takes $g_{-1}=g_0$. Leading passthrough frames instead advance the history at unity. Both full-band samples and LFE take this gain before any delay or analysis. Moving a time-varying gain past a delay of $d$ samples would replace $G[n-d]$ by $G[n]$ on the same input sample.

## 3. Parameter-band expansion and time interpolation

### 3.1 Parameter bands to QMF subbands

For each object in each frame, the bitstream selects a partition of the 64 QMF subbands into 1, 3, 5, 7, 9, 12, 15 or 23 parameter bands. Let $p(b)$ identify the band containing subband $b$ in that partition. For data point $d$, every subband in the same band takes the same coefficient.

$$
\widetilde D_{o,d,c,b}=D_{o,d,c,p(b)}.
$$

The common 12-band mapping is

$$
\begin{aligned}
\mathcal B_0 &= \lbrace 0 \rbrace, &
\mathcal B_1 &= \lbrace 1 \rbrace, &
\mathcal B_2 &= \lbrace 2 \rbrace, &
\mathcal B_3 &= \lbrace 3 \rbrace,\\
\mathcal B_4 &= \lbrace 4,5 \rbrace, &
\mathcal B_5 &= \lbrace 6,7 \rbrace, &
\mathcal B_6 &= \lbrace 8,9,10 \rbrace, &
\mathcal B_7 &= \lbrace 11,12,13 \rbrace,\\
\mathcal B_8 &= \lbrace 14,15,16,17 \rbrace, &
\mathcal B_9 &= \lbrace 18,\ldots,22 \rbrace,\\
\mathcal B_{10} &= \lbrace 23,\ldots,34 \rbrace, &
\mathcal B_{11} &= \lbrace 35,\ldots,63 \rbrace.
\end{aligned}
$$

Thus $p(b)=k$ if and only if $b\in\mathcal B_k$. [Section 6.4 of the reconstruction guide](joc-rebuilder-math.md) lists all eight mappings and gives the corresponding frequency intervals.

### 3.2 One-data-point interpolation

Let $P_{o,c,b}$ be the previous frame-end value and $D_{o,c,p(b)}$ the current target. When the object
has no previous state yet (the first frame of the stream, or the object's first appearance), a single
data point keeps all 24 slots at $D_{o,c,p(b)}$. With two data points,
the first 12 slots stay at $D_0$ and the last 12 slots still interpolate from $D_0$ to $D_1$ using the
second segment of section 3.3 (with $P$ set to $D_0$). The low-level `ejoc_renderer_process` entry starts from zero. The first-appearance rule here belongs to `ejoc_renderer_render_frame`.

With a previous state, the coefficient at slot $t=0\ldots23$ follows by dividing the interval from slot $-1$ to slot $23$ into 24 equal steps.

$$
\alpha_t=\frac{t+1}{24},
$$

$$
M_{o,c,b,t}=
(1-\alpha_t)P_{o,c,b}
+\alpha_tD_{o,c,p(b)}.
$$

The first slot has therefore advanced by $1/24$ of the ramp, while the last slot equals the current target.

$$
M_{o,c,b,23}=D_{o,c,p(b)}.
$$

This value then becomes the previous state for the next frame. Once an object's present flag goes from 1
to 0, it keeps being published with an all-zero matrix and its previous state is updated to zero until it
becomes present again.

### 3.3 Multiple data points


In the default mode
(`slope_idx=0`), two data points $D_0$ and $D_1$ interpolate as

$$
M_{o,c,b,t}=
\begin{cases}
(1-\alpha_t)P_{o,c,b}+\alpha_t D_0, & t = 0\ldots 10, \quad \alpha_t = \dfrac{t+1}{12},\\
D_0, & t = 11,\\
(1-\beta_t)D_0+\beta_t D_1, & t = 12\ldots 23, \quad \beta_t = \dfrac{t-11}{12}.
\end{cases}
$$

When no previous state exists, the same formulas apply with $P_{o,c,b}$ set to $D_0$.

Step mode (`slope_idx=1`) uses the raw 5-bit slot offsets $o_d$. Valid indices are 0 through 23 and must increase strictly. Keep $P$ up to but excluding $o_0$, then take $D_0$. If there is a second target, switch to $D_1$ at $o_1$. Each channel and subband stores the last effective coefficient for the next frame.

## 4. The analysis filter bank

The downmix configurations $k=0,\ldots,4$ select $N=5,7,7,5,7$ carriers respectively. A quadrature mirror filter bank (QMF) projects the gain-scaled input $\widetilde x_c[n]=G[n]x_c[n]$ onto 64 overlapping frequency bands. The positive frequency range extends to 24 kHz. The nominal spacing is $24000/64=375$ Hz and band $b$ is centered at $(b+1/2)375$ Hz. Each band produces one complex value per 64 new samples, or 750 values per second.

Set $s=24f+t$ and $n_s=64s+63$. For a lag $\ell$ from 0 to 639, let $w_\ell$ be the [analysis window](../src/qmf_tables.h) at storage index $639-\ell$. The kernel folds the weighted history into 128 entries by adding the five terms sharing a remainder modulo 128. Modulating each entry once gives the $64\times640$ analysis matrix and the output at one slot,

$$
A_{b,\ell}=-\frac{w_\ell}{128}
  \exp\left(j\frac{(2b+1)\pi}{128}(\ell\bmod128)\right),\qquad
X_{c,b,s}=\sum_{\ell=0}^{639} A_{b,\ell}\widetilde x_c[n_s-\ell].
$$

Here $j^2=-1$. Each carrier produces a $64\times24$ complex array per frame. We define $X$ on the input before alignment. The Chinese derivation defines $X$ on the actual analysis input, which already includes a 640-sample delay on L, R, C and the extra pair. Since $n_s-640=n_{s-10}$, the two descriptions give the same aligned values.

## 5. Alignment and surround phase

All carriers share a ten-slot reference delay. Configurations 3 and 4 additionally apply a quarter-cycle rotation to the two surround carriers in bands 1 through 63. The lowest band uses a symmetric complex finite impulse response (FIR) with 21 taps. Its center is already ten slots behind the current input. Let $\sigma=1$ for these configurations and 0 otherwise. The file pipeline normally locks the first valid phase setting. The standalone rebuilder can follow changes between valid frames.

$$
\widehat X_{c,b,s}=
\begin{cases}
-j X_{c,b,s-10}, & \sigma=1,\ c\in\{3,4\},\ b>0,\\
\sum_{i=0}^{20}h_i X_{c,0,s-20+i}, & \sigma=1,\ c\in\{3,4\},\ b=0,\\
X_{c,b,s-10}, & \text{otherwise}.
\end{cases}
$$

The histories cross frame boundaries. See [§5 and Appendix A](joc-rebuilder-math.md) for the tap values, the response after removing the delay and the limits of the phase interpretation.

## 6. Object matrix

At each time and frequency the real matrix has 15 rows and $N$ columns. Its weights multiply the real and imaginary parts of a carrier equally. The resulting subband value for each object is

$$
Z_{o,b,s}=\sum_{c=0}^{N-1}M_{o,c,b,t}\widehat X_{c,b,s}.
$$

## 7. Object inverse QMF

### 7.1 Subband reorder

Write the 64 complex subbands as 128 interleaved real values in `src`. For $k=0\ldots31$ the even bands are conjugated and the odd bands stored in reverse order.

$$
\begin{aligned}
\mathrm{zone}[2k] &= \mathrm{src}[4k],\\
\mathrm{zone}[2k+1] &= -\mathrm{src}[4k+1],\\
\mathrm{zone}[126-2k] &= \mathrm{src}[4k+2],\\
\mathrm{zone}[127-2k] &= \mathrm{src}[4k+3].
\end{aligned}
$$

Treat `zone` as 64 complex values and apply an unnormalized 64-point forward Fourier transform.

$$
F_k=
\sum_{n=0}^{63}
\mathrm{zone}_n
\exp\left(-j\frac{2\pi kn}{64}\right).
$$

### 7.2 Modulation and synthesis

Define the rotation coefficient ($\theta_k=\dfrac{\pi k}{128}$)

$$
r_k=\cos\frac{\pi k}{128}-j\sin\frac{\pi k}{128}=e^{-j\pi k/128},
$$

and compute

$$
R_k=F_k r_k.
$$

Restore the slot index on $R$ and use $r=0,\ldots,63$ for the sample within the slot. Successive slots contribute 640 samples each, separated by 64 samples. Thus ten contributions overlap. Even offsets use the real part and odd offsets the imaginary part,

$$
y_o^{\rm raw}[64s+r]=2\sum_{i=0}^9 w_{64i+r}
\begin{cases}
\Re R_{s-i}[r],&i\ \text{even},\\
\Im R_{s-i}[r],&i\ \text{odd}.
\end{cases}
$$

For a unit-gain reference path the filter-bank impulse response peaks at 577 samples. Adding the ten-slot alignment gives $577+640=1217$ samples relative to decoded PCM. A time-varying mixture can move the waveform peak.

## 8. LFE and output level

LFE bypasses the matrix and follows a matching delay. For linear user gain $S=10^{g_{\mathrm{dB}}/20}$ and $C(a)=\min(1,\max(-1,a))$, the normal output planes are

$$
p_0[n]=S C(G[n-1217]x_{\rm LFE}[n-1217]),\qquad
p_{o+1}[n]=S C(y_o^{\rm raw}[n]).
$$

Pre-stream samples are zero. Each plane is stored as float32. A positive user gain can exceed full scale after the clamp. The object gain carried by ID11 is a separate scene attribute. The default 1473-sample event offset accounts for the reference path's additional 256 samples of initial PCM padding. It leaves both the audio and its frame timestamps unchanged. [Appendix C](joc-rebuilder-math.md) describes the measured cases and their limits.
