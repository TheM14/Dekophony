# Mapping Multichannel PCM to Fixed-Position Objects

[中文](multichannel-pcm-math.md) · [Module README](../README.en.md) · [Input configuration](../README.en.md#input-configuration) · [Object audio model](../../../docs/object-audio.en.md)

Conventional multichannel PCM mixes have already been rendered for a nominal loudspeaker layout: each channel holds the summed signal intended for a specific speaker location. When playback targets headphones or a different loudspeaker layout, downstream renderers require a spatial reference position for every full-band channel. Multichannel PCM Source repackages interleaved multichannel PCM into planar object-audio frames and attaches a fixed room coordinate to each full-band channel.

This module performs a deterministic **channel-to-fixed-object mapping**. Each object corresponds directly to one input channel; the module performs no source separation, true-object recovery, or automatic spatial localization. Multiple instruments already mixed into one channel continue to share that channel's fixed coordinate. Positions come solely from the project's layout presets or caller-supplied coordinate overrides.

---

## 1. Input, Output, and Time Base

PCM represents waveforms as uniformly spaced real samples at $F_s = 48000\thinspace\mathrm{Hz}$ (sample period $1/F_s\thinspace\mathrm{s}$). Let $C$ denote the input channel count, $t \in \mathbb{Z}_{\ge 0}$ the global sample index, and $c \in \lbrace 0, \ldots, C - 1 \rbrace$ the input channel index. Sample instant $t$ corresponds to $t / F_s\thinspace\mathrm{s}$, with channel column vector

$$
\mathbf{x}[t] = (x_0[t], x_1[t], \ldots, x_{C-1}[t])^\mathsf{T} \in \mathbb{R}^C.
$$

Interleaved input stores all $C$ channel samples for instant $t$ contiguously. Concatenating all submitted input blocks into a one-dimensional array $u$ gives $x_c[t] = u[Ct + c]$. Thus 512 sample instants of 6-channel audio occupy $6 \times 512 = 3072$ `float32` elements and span $512 / 48000\thinspace\mathrm{s}$.

The output separates the low-frequency effects (LFE) channel from spatially positioned full-band channels. Let $L \in \lbrace 0, 1 \rbrace$ indicate whether the input layout includes LFE, so the full-band object count is $M = C - L$. The output column vector $\mathbf{y}[t] \in \mathbb{R}^{M+1}$ reserves $y_0[t]$ exclusively for LFE and assigns $y_1[t], \ldots, y_M[t]$ to the positioned full-band objects. When $L = 0$, $y_0[t] = 0$ identically; no low-frequency signal is synthesized from other channels.

---

## 2. Channel Permutation Matrix and Uniform Gain

For each input channel $c$, define the LFE indicator $\ell_c \in \lbrace 0, 1 \rbrace$ ($\ell_c = 1$ for LFE, 0 otherwise). Excluding LFE, full-band channels retain their original order; since $\sum_{i=0}^{c-1} \ell_i$ LFE channels precede channel $c$, its output plane index is

$$
p(c) =
\begin{cases}
0, & \ell_c = 1,\\
1 + c - \displaystyle\sum_{i=0}^{c-1} \ell_i, & \ell_c = 0.
\end{cases}
$$

The empty sum for $c = 0$ is zero, and the leading 1 accounts for the reserved LFE plane (plane 0). Define the binary mapping matrix $\mathbf{P} \in \lbrace 0, 1 \rbrace^{(M+1) \times C}$ with output plane row $r \in \lbrace 0, \ldots, M \rbrace$ and input channel column $c \in \lbrace 0, \ldots, C - 1 \rbrace$:

$$
P_{r,c} =
\begin{cases}
1, & r = p(c),\\
0, & r \ne p(c).
\end{cases}
$$

Each column contains exactly one 1 and each row at most one 1, so $\mathbf{P}$ reorders storage without mixing channels. Given a uniform gain $G$ (in dB), the linear scale factor is $g = 10^{G/20}$ (inverting $G = 20\log_{10} g$), yielding

$$
\mathbf{y}[t] = g\thinspace\mathbf{P}\thinspace\mathbf{x}[t].
$$

The implementation precomputes $p(c)$ and multiplies every copied sample (including LFE) once by `float32` gain $g$, leaving per-object metadata gains at unity to prevent double scaling. At the default $G = 0\thinspace\mathrm{dB}$ ($g = 1$), disjoint unit entries across columns ensure $\mathbf{P}^\mathsf{T}\mathbf{P} = \mathbf{I}_C$, preserving per-channel sample energy through the mapping itself (final playback levels still depend on downstream rendering).

**5.1 worked example.** For input order FL, FR, FC, LFE, BL, BR, $p = (1, 2, 3, 0, 4, 5)$. An input instant $(0.1, 0.2, 0.3, 0.4, 0.5, 0.6)^\mathsf{T}$ at $G = 0\thinspace\mathrm{dB}$ maps to

$$
\mathbf{y}[t] = (0.4, 0.1, 0.2, 0.3, 0.5, 0.6)^\mathsf{T}.
$$

Plane 0 holds LFE, while plane 4 carries BL and receives the back-left fixed coordinate in Section 3.

---

## 3. Fixed Coordinates and Q15 Quantization

### 3.1 Preset Room Coordinates

Preset positions use dimensionless centered coordinates $(x, y, z) \in [-1, 1]^3$ with the room center at the horizontal origin, ear level at $z = 0$, and positive axes pointing right, forward, and up (unsubscripted $x$ denotes horizontal position, distinct from waveform $x_c[t]$). These coordinates represent nominal room locations rather than physical loudspeaker angles or distances:

| Channel | Nominal location | $(x, y, z)$ | $(q_x, q_y, q_z)$ |
|---|---|---|---|
| FL | Front left | $(-1, 1, 0)$ | $(0, 0, 0)$ |
| FR | Front right | $(1, 1, 0)$ | $(32767, 0, 0)$ |
| FC | Front center | $(0, 1, 0)$ | $(16384, 0, 0)$ |
| BL | Back left | $(-1, -1, 0)$ | $(0, 32767, 0)$ |
| BR | Back right | $(1, -1, 0)$ | $(32767, 32767, 0)$ |
| SL | Side left | $(-1, 0, 0)$ | $(0, 16384, 0)$ |
| SR | Side right | $(1, 0, 0)$ | $(32767, 16384, 0)$ |

Layout 2.0 uses the first two rows, 5.1 uses the first five rows, and 7.1 uses all seven; LFE routes by low-frequency label without spatial coordinates. Channel orders and presets are defined in the [channel layout table](../src/channel_layout.cpp) (in particular, the back-surround convention BL/BR for 5.1 cannot be inferred from channel count alone).

### 3.2 Linear Coordinate Mapping and Q15 Quantization

The [common scene format](../../../docs/object-audio.en.md) stores coordinates as Q15 integers. Mapping $x \in [-1, 1]$ linearly onto $[0, 1]$ with $u_x(-1) = 0, u_x(1) = 1$ gives $u_x = (x + 1)/2$; depth $u_y \in [0, 1]$ increases front-to-back, so $u_y(1) = 0, u_y(-1) = 1$ gives $u_y = (1 - y)/2$:

$$
u_x = \frac{x + 1}{2}, \qquad
u_y = \frac{1 - y}{2}.
$$

Elevation is signed (positive above ear level, negative below), so $u_z = z$ directly without the horizontal shift (applying the horizontal shift would erroneously elevate $z = 0$ to $1/2$).

With Q15 step $2^{-15}$, let $R(v)$ round to the nearest integer (midpoint ties away from zero) and clamp to $[-32767, 32767]$:

$$
Q(u) = \min\bigl(32767, \max(-32767, R(32768u))\bigr), \qquad
(q_x, q_y, q_z) = \bigl(Q(u_x), Q(u_y), Q(z)\bigr).
$$

For example, side left $(-1, 0, 0)$ has zero depth and height yet encodes to $q_y = 16384$ and $q_z = 0$. The approximate inverse $(2q_x/32768 - 1, 1 - 2q_y/32768, q_z/32768)$ has finite precision due to rounding and endpoint saturation (e.g., $q_x = 32767$ gives $1 - 2/32768$). Rosella instead uses the [common grid conversion](../../../docs/object-audio.en.md), which maps $q_x = 32767$ exactly to 1 and clamps negative dynamic elevations to zero.

### 3.3 Initial Scene Declaration and Inheritance

Each full-band channel is declared as `kDynamic` (representing explicit coordinates, with a stationary point as a special case); when LFE is present, a `kBed` declaration labeled `kLfe` precedes the full-band declarations. Consequently, positioned object $m$ ($1 \le m \le M$) occupies PCM plane $m$ and zero-based scene declaration index $m - 1 + L$ (e.g., FL is plane 1, declaration 0 in 2.0, and plane 1, declaration 1 in 5.1).

The first frame carries a single metadata block effective immediately at sample 0 with zero offset and zero ramp duration. Because PCM channels and preset coordinates are already aligned at sample 0, no JOC metadata delay compensation is required. Subsequent frames omit metadata and inherit the initial scene; resetting re-emits the initial scene on the next frame.

---

## 4. Framing, Planar Layout, and Short Final Frames

Let frame $f \in \mathbb{Z}_ {\ge 0}$ contain $N_f$ samples per channel with starting timestamp $T_0 = 0$ and $T_{f+1} = T_f + N_f$. For intra-frame sample index $0 \le n < N_f$ and output plane $0 \le r \le M$, the planar buffer $v_f$ stores

$$
v_f[r N_f + n] = y_r[T_f + n]
= g \sum_{c=0}^{C-1} P_{r,c}\thinspace u\bigl[C(T_f + n) + c\bigr].
$$

Adjacent planes are strided by the frame's actual sample count $N_f$. Regular frames use $N_f = 1536$ (32 ms) to align with existing rendering pipelines; this is an engineering chunking choice rather than an intrinsic requirement of multichannel PCM.

**Short final frame example.** Pushing 512, 1024, and 37 samples per channel buffers the first chunk, completes one regular frame $(T_0, N_0) = (0, 1536)$ on the second, and emits a short final frame $(T_1, N_1) = (1536, 37)$ on `finish()` (1573 samples total). In the short frame, plane 1 starts at offset 37; both C++ renderers accept this 37-sample frame directly.

The [C streaming adapter](../../../core/stream/stream.cpp) applies fixed-stride tail padding on direct-rendered and 16-plane compatibility outputs: when forwarding the 37-sample tail frame to the speaker renderer or Rosella, it keeps the actual plane count, copies each plane's 37 samples into a 1536-sample stride, and appends 1499 zeros per plane; only `DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` additionally pads unused planes up to 16. Thus `samples_in` remains 1573 while speaker and fixed-16-object outputs emit 3072 samples; binaural output length also depends on filterbank latency and tail draining.
