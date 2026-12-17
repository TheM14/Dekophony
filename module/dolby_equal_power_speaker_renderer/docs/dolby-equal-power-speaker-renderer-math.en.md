# Mathematical Model of the Dolby Equal-Power Speaker Renderer

[中文](dolby-equal-power-speaker-renderer-math.md) · [Module README](../README.en.md) · [Interface & channel order](../README.en.md#output-and-channel-order) · [Object audio model](../../../docs/object-audio.en.md)

In object-based multichannel audio, each independent source consists of an audio waveform paired with time-varying spatial attributes. The speaker renderer determines, at every sample instant, the amplitude weight distributing each source waveform to each loudspeaker of the target playback layout (such as 5.1, 7.1, or 7.1.4), reconstructing spatial images and trajectories across layouts of different scale.

The renderer accepts separated object waveforms (from JOC reconstruction or fixed-position multichannel PCM), object audio metadata (OAMD), and a target layout, and outputs multichannel PCM at the same sample rate and length. Rendering operates on two decoupled time scales: at metadata block updates, spatial coordinates, zones, source size, programme trim, and surround warp determine a **target gain matrix**; during sample-wise mixing, element-wise linear interpolation across 32-sample control blocks produces the **instantaneous gain matrix** that weights and sums the input waveforms. Smooth perceived motion arises from this continuous evolution of mixing gains.

This document specifies the Dolby equal-power speaker rendering algorithm implemented by [`dekophony::dolby_equal_power::Renderer`](../include/dekophony/dolby_equal_power_speaker.h) (the generic [`dekophony::speaker::Renderer`](../../../include/dekophony/speaker_renderer.h) interface defines only session lifecycle, object frames, and PCM output without mandating a panning law). The equal-power law derived in Section 3 governs point-source panning; programme trim (Section 5), surround downmix (Section 8), and element-wise temporal interpolation (Section 9) can each alter the sum of squared gains.

Throughout this document we distinguish five categories of statements: **public conventions and data models** (object-frame structure and timing), **mathematical derivations** (equal-power laws, matrix dimensions, ramp equations, downmix algebra), **implementation conventions** (speaker coordinates, zone tables, empirical compensation curves, size diffusion kernels, and ISF expansion tables), **numerical verification** (impulse worked examples and unit-test cross-checks), and **unconfirmed design rationales** (empirical constants and legacy metadata-scheduling compatibility behavior). Geometry and energy conservation alone do not uniquely determine those lookup tables or empirical parameters.

---

## 1. Inputs, Coordinate System, and Signal Flow

### 1.1 PCM Planes and Scene Declarations

PCM represents audio at a constant sample rate $F_s = 48000\thinspace\mathrm{Hz}$ (period $1/F_s\thinspace\mathrm{s}$). Callers submit audio in frames (1536 samples, or 32 ms, for standard JOC frames), each carrying zero or more metadata blocks, while the mixer advances gain state on **32-sample control blocks** ($\approx 0.667\thinspace\mathrm{ms}$). Audio frames, metadata blocks, and control blocks have independent boundaries.

| Symbol | Definition and range |
|---|---|
| $N, n$ | Samples per PCM plane in a frame and intra-frame sample index, $0 \le n < N$ |
| $M, s$ | Full-band plane count and plane index; $s = 0$ is reserved for LFE, $s = 1, \ldots, M$ for full-band objects |
| $D, d$ | Number of scene declarations and declaration index, $0 \le d < D$ (may exceed available PCM planes) |
| $b$ | Zero-based metadata block index within a frame; each block defines targets for all $D$ declarations |
| $J_c, i$ | Computation-layout channel count and internal speaker index, $0 \le i < J_c$ (warp 2/3 may use an intermediate layout with rear surrounds) |
| $J, j, k$ | Target-layout channel count, target internal speaker index, and interleaved output channel index, $0 \le j, k < J$ |

Denote the single-frame input matrix by $\mathbf{X} \in \mathbb{R}^{(M+1)\times N}$, where $X_{s,n}$ corresponds to `pcm_planar[s * N + n]` stored as `float32`. OAMD declarations comprise fixed Beds (routed by channel label), Intermediate Spatial Format (ISF) basis channels, and dynamic objects (carrying explicit 3D positions); all three map to gain rows over the output layout.

Let $\ell_d \in \lbrace 0, 1 \rbrace$ be 1 if declaration $d$ is LFE or LFE2 and 0 otherwise. Non-LFE declarations occupy planes $1, \ldots, M$ in declaration order, giving the plane mapping

$$
s(d) =
\begin{cases}
0, & \ell_d = 1,\\
1 + \displaystyle\sum_{r=0}^{d-1}(1 - \ell_r), & \ell_d = 0.
\end{cases}
$$

For example, declarations ordered L, R, C, LFE, dynamic object map to planes $1, 2, 3, 0, 4$; both LFE labels share plane 0. Declarations with $s(d) > M$ contribute zero audio while still updating control state; unpaired PCM planes are ignored. Inactive declarations preserve their indices with a zero target gain row.

### 1.2 Normalized Room Coordinates and Loudspeaker Coordinates

With the listener facing the screen, normalized room axes $u$ (left-to-right), $v$ (front-to-rear), and $w$ (upward) are dimensionless panning coordinates without physical length units or propagation delay.

Dynamic objects supply Q15 integers (unit step $1/32768$) with $q_x, q_y \in [0, 32767]$ and $q_z \in [-32767, 32767]$. Active panning coordinates are

$$
u = \frac{q_x}{32768}, \qquad
v = \frac{q_y}{32768}, \qquad
w =
\begin{cases}
\max(0, q_z / 32768), & \text{elevation enabled},\\
0, & \text{elevation disabled}.
\end{cases}
$$

Front-left is $(0, 0, 0)$, front-center is $(0.5, 0, 0)$, and the positive endpoint $p_{\max} = 32767/32768$ lies slightly below 1. Negative elevations project onto the listener plane while preserving their sign in raw metadata. Below, $[a]_0^1 = \min(1, \max(0, a))$ denotes clamping to $[0, 1]$.

Layout names encode floor full-band channels, LFE channels, and height channels (e.g., 7.1.4 has 12 channels, 11 participating in panning; LFE receives no low-frequency extraction from full-band objects). The table below lists zone-0 Q15 loudspeaker coordinates (left/right pairs separated by `/`; divide by 32768 for panning):

| Speaker | $q_x$ | $q_y$ | $q_z$ |
|---|---:|---:|---:|
| L / R (front left / right) | 0 / 32767 | 0 | 0 |
| C (center) | 16384 | 0 | 0 |
| Lw / Rw (front wide) | 0 / 32767 | 5285 | 0 |
| Ls / Rs (side surrounds when rears exist) | 0 / 32767 | 16384 | 0 |
| Ls / Rs (sole surround pair in 5.1 family) | 0 / 32767 | 32767 | 0 |
| Lrs / Rrs (rear surrounds, incl. 4.0 rears) | 0 / 32767 | 32767 | 0 |
| Ltf / Rtf (top front) | 7928 / 24840 | 7928 | 32767 |
| Ltm / Rtm (top middle) | 7928 / 24840 | 16384 | 32767 |
| Ltr / Rtr (top rear) | 7928 / 24840 | 24840 | 32767 |

Identically named speakers can occupy different coordinates across layouts (e.g., Ls in 5.1 vs. 7.1 differs by half the room depth), and height speakers sit narrower than floor walls; panning therefore recomputes per target layout.

### 1.3 Processing Pipeline Summary

| Stage | Operation | Output and section |
|---|---|---|
| Open layout / update programme control | Select trim by final layout; select warp coordinate map or downmix matrix | Computation layout, geometry, trim config, downmix matrix $\mathbf{F}$ (§2, §5, §8) |
| Each metadata block, dynamic object | Select zone, apply front-back balance, evaluate point/snap/divergence/size branch | Computation-layout vector $\mathbf{p}_d \in \mathbb{R}^{J_c}$ (§2–4) |
| Each Bed or ISF source | Match/fallback/distribute Bed channel or read expanded ISF matrix row | Computation-layout vector $\mathbf{p}_d \in \mathbb{R}^{J_c}$ (§6–7) |
| Assemble block target | Fold surrounds via $\mathbf{F}$, scale by trim $\gamma_d$ and object `gain_q` | Target matrix $\mathbf{T}^{(b)} \in \mathbb{R}^{D \times J}$ (§8) |
| Each 32-sample control block & sample | Switch targets on grid and interpolate element-wise | Instantaneous gain matrix $\mathbf{G}[n] \in \mathbb{R}^{D \times J}$ (§9) |
| Sample-wise mixing | Index planes via $s(d)$, multiply-accumulate, permute via $\pi(k)$ | Interleaved output $\mathbf{Y} \in \mathbb{R}^{N \times J}$ (§10) |

---

## 2. Computation Layout, Panning Zones, and Front-Back Balance

### 2.1 Four `warp_mode` Definitions

For target layouts with a single surround pair (4.0, 5.1, 5.1.2, 5.1.4), `warp_mode` selects one of four mutually exclusive behaviors. **Warp 0 performs direct panning; warp 1 transforms floor longitudinal coordinates prior to panning; warp 2 and warp 3 preserve raw coordinates, pan on an intermediate layout with separate side and rear surrounds, and fold surrounds via distinct downmix matrices.** Letting $v_f^0, v_h^0$ denote pre-balance floor and height longitudinal coordinates:

| Mode | Panning layout | $v_f^0$ | $v_h^0$ | Surround gain post-processing |
|---|---|---|---|---|
| warp 0 (direct) | Target layout | $v$ | $v$ | None (identity) |
| warp 1 (Y-axis stretch) | Target layout | $\min(2v, 1)$ | $v$ | None (identity) |
| warp 2 (PLIIx downmix) | Intermediate layout | $v$ | $v$ | Rear surrounds fold to both same-side and opposite-side surrounds (§8.1) |
| warp 3 (Standard Lo/Ro downmix) | Intermediate layout | $v$ | $v$ | Rear surrounds fold to same-side surrounds only (§8.2) |

**Warp 1 coordinate transform.** Write front-to-rear depth as $Y = v = q_y / 32768$ (sources using centered forward-positive $y$ must first convert via $v = (1 - y)/2$ and quantize—never stretch $y$ directly). Fixing the front wall at 0 and mapping the room midline $Y = 0.5$ to the rear wall 1 gives

$$
Y' = v_f^0 = \min(2Y, 1) =
\begin{cases}
2Y, & 0 \le Y < 0.5,\\
1, & 0.5 \le Y \le 1.
\end{cases}
$$

Thus $Y = 0.25$ maps to $0.5$, while both $Y = 0.5$ and $Y = 0.75$ saturate at $1$ on the floor layer. Height panning and position trim still start from the unwarped $Y$ before applying Section 2.3 balance, and scene coordinates are never mutated.

**Warp 2 and warp 3 intermediate layouts.** Neither mode stretches $Y$; instead, targets 4.0, 5.1, 5.1.2, and 5.1.4 pan on intermediate layouts 6.0, 7.1, 7.1.2, and 7.1.4, respectively, keeping side and rear gains distinct before matrix downmix in Section 8. Downmixing acts directly on per-source gain vectors without generating intermediate multichannel PCM.

The remaining eight target layouts (2.0, 3.1, 6.0, 7.1, 7.1.2, 7.1.4, 9.1.4, 9.1.6) render directly on the target layout with unwarped $v$ under all modes. Programme trim always selects its configuration from the final target layout.

### 2.2 Panning Zones

Zones restrict the candidate speaker subset for a dynamic object. Taking the low 3 bits of `zone_idx`, values 0–6 select zones 0–6 and 7 wraps to 0. Each layout defines its own per-zone geometry and row groupings ([`speaker_layouts.h`](../src/speaker_layouts.h)); zones cannot be inferred by naively deleting missing speakers. For 7.1.4:

| Zone | Floor candidates | Height candidates |
|---|---|---|
| 0 | L, R, C, Ls, Rs, Lrs, Rrs | Ltf/Rtf, Ltr/Rtr |
| 1 | L, R, C, Ls, Rs | Ltf/Rtf, Ltr/Rtr |
| 2 | L, R, C, Lrs, Rrs | Ltf/Rtf, Ltr/Rtr |
| 3 | C, Lrs, Rrs | Ltf/Rtf, Ltr/Rtr |
| 4 | L, R, C | Ltf/Rtf, Ltr/Rtr |
| 5 | Ls, Rs, Lrs, Rrs | Ltf/Rtf, Ltr/Rtr |
| 6 | L, R, C | Ltf/Rtf |

Zone restriction applies before panning, so equal-power distribution across a restricted subset generally differs from panning over the full layout and zeroing excluded speakers.

### 2.3 Front-Back Balance

Explicit trim may specify listener-plane and height front-back balance values $b_f, b_h \in [-1, 1]$. Each balance parameter $b$ quantizes to a signed slope adjustment

$$
a(b) = \operatorname{sgn}(b)\frac{\operatorname{roundEven}(16|b|)}{18},
$$

using round-to-nearest-even. Retaining 0.05 immobile margins at both front and rear walls and peaking linearly at room center $v = 0.5$ gives

$$
B(v, b) = v + a(b)\max\bigl(0, \min(v - 0.05, 0.95 - v)\bigr).
$$

At $v = 0.5$, $b = 1$ shifts depth by $0.45 \times 16 / 18 = 0.4$. Slopes $1 + a$ and $1 - a$ remain strictly positive since $|a| \le 16/18 < 1$, preserving front-to-back ordering. Constants 0.05, 16, and 18 are fixed implementation parameters. Blending floor and height maps linearly by elevation $w$,

$$
B_w(v) = (1 - w)B(v, b_f) + w B(v, b_h),
$$

yields panning depths $v_f = B_w(v_f^0)$ and $v_h = B_w(v_h^0)$ and trim depth $v_t = B_w(v)$, confining warp 1 stretching to floor panning. When trim is automatic, disabled, or bypassed for the declaration, $B_w$ is the identity.

---

## 3. Equal-Power Point-Source Panning

### 3.1 One-Dimensional Equal-Power Interpolation

Distributing one signal $x[n]$ across two loudspeakers with non-negative gains $a_0, a_1$ produces total electrical signal energy $(a_0^2 + a_1^2)\sum_n x[n]^2$. Requiring $a_0^2 + a_1^2 = 1$ keeps electrical sum-of-squares constant during panning (room acoustic pressure additionally depends on phase, propagation, and reflections).

For adjacent co-axial coordinates $c_0 < c_1$ and target $c \in [c_0, c_1]$, define normalized progress $\lambda = (c - c_0)/(c_1 - c_0) \in [0, 1]$ and quarter-circle weights

$$
P_0(\lambda) = \cos\left(\frac{\pi\lambda}{2}\right), \qquad
P_1(\lambda) = \sin\left(\frac{\pi\lambda}{2}\right).
$$

Gains move continuously from $(1, 0)$ to $(0, 1)$ with midpoint $(1/\sqrt{2}, 1/\sqrt{2})$. Coordinates beyond outer endpoints clamp to the nearest speaker; a single-speaker row always takes gain 1.

### 3.2 Intra-Row, Inter-Row, and Layer-to-Layer Interpolation

Within each layer, speakers are grouped into horizontal rows by $v$ and sorted by $u$ within each row (e.g., 5.1 front row L, C, R and rear row Ls, Rs). Because rows have distinct lateral spacing, horizontal weights $h_i(u)$ are computed per row via Section 3.1 (zero for non-bracketing speakers), and row weights $a_r(v_{\mathrm{layer}})$ are computed across row depths by the same rule, where $r(i)$ denotes the row containing speaker $i$:

$$
p_i^{\mathrm{layer}} = h_i(u)\thinspace a_{r(i)}(v_{\mathrm{layer}}).
$$

One-dimensional zones use row weight 1; two-dimensional zones include inter-row weights. Because each row and inter-row partition satisfies the equal-power law, the layer vector has unit $\ell_2$ norm:

$$
\sum_i \bigl(p_i^{\mathrm{layer}}\bigr)^2
= \sum_r a_r^2 \sum_{i : r(i) = r} h_i^2
= \sum_r a_r^2 = 1.
$$

In three-dimensional zones, zero-extended $J_c$-dimensional floor and height vectors $\mathbf{p}_f, \mathbf{p}_h$ (evaluated at $v_f, v_h$) have disjoint supports and combine along elevation via the same quarter-circle law:

$$
\mathbf{p}_{\mathrm{point}} =
\begin{cases}
\mathbf{p}_f, & \text{no height layer, elevation disabled, or } w = 0,\\
P_0(w)\mathbf{p}_f + P_1(w)\mathbf{p}_h, & 0 < w < p_{\max},\\
\mathbf{p}_h, & w \ge p_{\max}\text{ with available height layer}.
\end{cases}
$$

Snapping $w \ge p_{\max}$ to $\mathbf{p}_ h$ eliminates residual floor bleed at maximum Q15 height $32767/32768$. Even when a zone lacks height speakers, elevation-enabled objects still retain $w$ during Section 5 trim evaluation. Equal-power conservation holds strictly for $\mathbf{p}_ {\mathrm{point}}$ alone.

---

## 4. Snap, Divergence, and Source Size

Within each metadata block, a dynamic object enters exactly one mutually exclusive branch in strict priority order: **snap $\to$ non-zero divergence $\to$ active size $\to$ point source**. If snap is enabled but fails its distance test, the branch falls back directly to point panning without evaluating divergence or size. Denote by $\mathbf{P}(u) \in \mathbb{R}^{J_c}$ the Section 3 point-panning vector evaluated at lateral coordinate $u$ with fixed Section 2 depths, elevation, and zone.

### 4.1 Speaker Snap

Evaluate $\mathbf{P}(u)$ and pick the first speaker $i_\ast$ in zone-table order achieving maximum gain, with coordinates $(u_\ast, v_\ast, w_\ast)$. Compute squared Euclidean distance using the unwarped/unbalanced horizontal coordinates $(u, v)$ and active height $w$:

$$
d_\ast^2 = (u - u_\ast)^2 + (v - v_\ast)^2 + (w - w_\ast)^2.
$$

If $d_\ast^2 < 0.04$ (radius threshold 0.2, an implementation constant), replace the panning vector with the standard basis vector $\mathbf{e}_ {i_\ast}$ and evaluate Section 5 trim at $(u_\ast, v_\ast, w_\ast)$; otherwise keep $\mathbf{P}(u)$ and the original trim coordinates. Candidate selection uses balanced/warped gains while the distance test uses raw horizontal coordinates.

### 4.2 Divergence

For Q15 divergence parameter $q_{\mathrm{div}}$, split the source into two laterally symmetric virtual points clamped inside $[0, 1]$ ($u - \delta \ge 0$, $u + \delta \le 1$):

$$
\delta = \min(q_{\mathrm{div}} / 32768,\ u,\ 1 - u), \qquad
\mathbf{p}_d = \mathcal{N}_{64}\bigl(\mathbf{P}(u - \delta) + \mathbf{P}(u + \delta)\bigr),
$$

where the double-precision safe normalization operator $\mathcal{N}_{64}$ restores unit norm when both virtual points excite shared speakers:

$$
\mathcal{N}_{64}(\mathbf{a})_i = \min\left(1,\ \frac{a_i}{\max\bigl(10^{-5}, \sqrt{\sum_j a_j^2}\bigr)}\right).
$$

Zero vectors remain zero; on a side wall ($\delta = 0$), summing identical unit vectors and normalizing recovers the original direction. Trim is evaluated once at the original object position.

### 4.3 Source Size

Source size controls spatial spread. With `size_mode = 1` (isotropic) or `2` (per-axis) and non-negative Q15 integers $(q_1, q_2, q_3)$, the implementation collapses all three axes by integer division into one scalar:

$$
s_{\mathrm{size}} = \frac{\lfloor (q_1 + q_2 + q_3) / 3 \rfloor}{32768}.
$$

Elongated and spherical shapes sharing the same mean thus map to the same $s_{\mathrm{size}}$. Piecewise-linear interpolation over five knots $(s_a, t_a), (s_b, t_b)$ determines kernel width $t$:

| $s_{\mathrm{size}}$ | 0 | 0.2 | 0.5 | 0.75 | 1 |
|---|---:|---:|---:|---:|---:|
| $t$ | 0 | 0.075 | 0.25 | 0.45 | 0.7 |

$$
t = t_a + \frac{s_{\mathrm{size}} - s_a}{s_b - s_a}(t_b - t_a).
$$

Because valid Q15 values stay below 1, the last knot serves only to set the final slope (e.g., $s_{\mathrm{size}} = 0.1 \Rightarrow t = 0.0375$, inside the transition band). The diffusion kernel $\mathbf{S}(\mathbf{r}, t) \in \mathbb{R}^{J_c}$ (Appendix A) queries a single blended depth:

$$
\mathbf{r} = \bigl(u,\ (1 - w)v_f + w v_h,\ w\bigr).
$$

Setting $\theta = \pi(20t)/2$ (with $(\cos\theta, \sin\theta) = (0, 1)$ when $20t \ge 0.99996948$), the final panning vector is

$$
\mathbf{p}_d =
\begin{cases}
\mathbf{P}(u), & t < 0.000025,\\
\mathcal{N}_{64}\bigl(\tfrac{1}{2}\cos\theta\thinspace\mathbf{P}(u) + \tfrac{1}{2}\sin\theta\thinspace\mathbf{S}(\mathbf{r}, t)\bigr), & 0.000025 \le t \le 0.05,\\
\mathbf{S}(\mathbf{r}, t), & t > 0.05.
\end{cases}
$$

Above $t = 0.05$, the diffusion kernel output is used directly without $\mathcal{N}_{64}$. Although the internal helper accepts a priority-based object budget, the public renderer passes budget 0 (unlimited), so `priority_q` does not gate size rendering on the public path.

---

## 5. Programme Trim and Level Compensation

Programme trim adjusts object levels across playback layouts of different scale via a scalar $\gamma_d > 0$ multiplying the declaration's entire gain vector. Decibel values $A$ (dB) and linear ratios $g$ obey $A = 20\log_{10} g$ and $g = 10^{A/20}$ ($0\thinspace\mathrm{dB} \leftrightarrow 1$, $-6\thinspace\mathrm{dB} \approx 0.501$).

### 5.1 Configuration Selection

The `carries_trim` flag in the [layout lookup table](../src/speaker_layout_lookup.cpp) enables dynamic-object and Bed trim on eight layouts (2.0, 3.1, 4.0, 5.1, 6.0, 7.1, 5.1.2, 5.1.4) and disables it on 7.1.2, 7.1.4, 9.1.4, and 9.1.6 (ISF uses its own rule in Section 7.2).

- `global_trim_mode = 0` (or no trim received) selects automatic trim; `1` disables trim ($\gamma_d = 1$); `2` looks up a 9-entry per-layout configuration table using the final target layout.
- Let $S$ be the target layout's total side and rear surround count and $H$ its height count. Map $S$ across $\lbrace 0 \rbrace$, $\lbrace 2, 3 \rbrace$, and all other counts to $f \in \lbrace 0, 1, 2 \rbrace$, and map $H$ across $\lbrace 0 \rbrace$, $\lbrace 2 \rbrace$, and all other counts to $h \in \lbrace 0, 1, 2 \rbrace$; the zero-based configuration index is $f + 3h$ (e.g., $1 + 3 = 4$ for 5.1.2).
- Under mode 2, missing or default records fall back to automatic trim, disabled records yield unity, and explicit records provide three levels plus two balance parameters. Per-declaration trim bypass overrides all settings to disable balance and level trim for that declaration while preserving `warp_mode` and object `gain_q`.

### 5.2 Automatic Level Compensation

For the eight trim-enabled layouts, maximum attenuation (in dB) is

$$
A_L = -\max\bigl(4.5 - 3\min(S / 4, 1) - 1.5\min(H / 4, 1),\ 0\bigr)\ \mathrm{dB}.
$$

| Target layout | 2.0, 3.1 | 4.0, 5.1 | 6.0, 7.1 | 5.1.2 | 5.1.4 |
|---|---:|---:|---:|---:|---:|
| $A_L$ (dB) | −4.5 | −3 | −1.5 | −2.25 | −1.5 |

At trim coordinates $(u_c, v_c, w_c)$ (normally $(u, v_t, w)$, or snapped speaker coordinates when snap fires), attenuation saturates at $v_c = 0.6$ and adds height attenuation above $w_c = 0.2$, clamped to 1:

$$
\rho = \left[\left[\frac{v_c}{0.6}\right]_0^1 + \left[\frac{w_c - 0.2}{0.8}\right]_0^1\right]_0^1, \qquad
\gamma_d = 10^{A_L \rho / 20}.
$$

In 5.1, front-center floor gives $\rho = 0 \Rightarrow \gamma_d = 1$, while the rear wall gives $\rho = 1 \Rightarrow \gamma_d \approx 0.70795$. These dB limits and thresholds (0.6, 0.2) are empirical implementation curves not derivable from equal-power panning.

### 5.3 Explicit Level Compensation

Given explicit surround, height, and center trims $A_s, A_h, A_c$ (in dB; surround and height are capped at 0 dB while center is signed), spatial weights are

$$
r_s = [2v_c]_0^1 (1 - w_c), \qquad
r_h = w_c, \qquad
r_c = 1 - \bigl[10\bigl(\max(|u_c - 0.5|, v_c, |w_c|) - 0.05\bigr)\bigr]_0^1,
$$

and the scalar gain combines all three terms in dB:

$$
\gamma_d = 10^{\bigl(r_s\min(A_s, 0) + r_h\min(A_h, 0) + r_c A_c\bigr)/20}.
$$

Weights need not sum to 1 and scale the object's entire gain vector (rather than the center output channel alone). Disabled or bypassed trim sets $\gamma_d = 1$.

---

## 6. Fixed Bed and LFE Routing

Fixed Bed declarations carry explicit channel labels. Present speakers receive direct one-to-one routing; missing speakers are approximated from reference points or candidate weight tables. This section applies strictly to input scene declarations and is independent of master-exporter Bed track layouts.

### 6.1 Exact Match, Geometric Proximity, and Reference Fallback

The renderer first matches by exact channel name in the computation layout (LFE2 matches LFE; layouts without LFE yield a zero row for low-frequency declarations). Unmatched non-LFE labels convert their fixed centered Cartesian coordinates $(X_a, Y_a, Z_a)$ ($+X_a$ right, $+Y_a$ forward, horizontal axes in $[-1, 1]$) into room coordinates:

$$
(u_a, v_a, w_a) = \left(\frac{X_a + 1}{2},\ \frac{1 - Y_a}{2},\ Z_a\right),
$$

and accept the nearest non-LFE speaker $i$ within normalized Euclidean distance 0.05, assigning standard basis vector $\mathbf{e}_i$.

The [Bed routing table](../src/bed_routing.cpp) additionally defines 38 Q15 reference points (index 3 marking non-spatial LFE) to map input labels for fallback/trim and output speakers for multi-speaker distribution:

| Label | L / R | C | LFE | Ls / Rs | Lrs / Rrs | Top front | Top mid | Top rear | Wide | LFE2 |
|---|---|---|---|---|---|---|---|---|---|---|
| Ref. ID | 0 / 1 | 2 | 3 | 4 / 5 | 6 / 7 | 13 / 14 | 17 / 18 | 21 / 22 | 11 / 12 | 3 |

Without a direct speaker, ordinary labels fall back to zone-0 point panning (Section 3) at their reference point (height reference points move laterally to the side walls $q_x = 0$ or $32767$ before normalization). Warp 1 stretches floor depth on this fallback path; dynamic front-back balance does not apply to Beds.

### 6.2 Multi-Speaker Bed Distribution

When `b_bed_chan_distribute` is true, Appendix B constructs a candidate weight vector $\mathbf{a} \in \mathbb{R}^{J_c}$ from `bed_mask` and available speakers. Non-height labels missing a direct speaker fall back first, whereas height labels still attempt distribution. For non-height rows whose weights are all 0 or 1, direct routing is retained; otherwise, a single non-zero weight becomes 1, multiple non-zero weights normalize to $\mathbf{p}_d = \mathbf{a} / \lVert\mathbf{a}\rVert_2$, and an all-zero vector falls back to reference-point panning.

**Worked example.** Given a `bed_mask` with side surrounds only (no rear surrounds) rendered to 7.1, Appendix B assigns Ls raw weights $(1, c)$ on side and rear surrounds with $c = 0.53703177$. Dividing by $\sqrt{1 + c^2}$ yields $(0.881, 0.473)$ with unit sum of squares; final 7.1 output places rear surrounds ahead of side surrounds.

Direct and distributed Beds evaluate Section 5 trim once at the **source label's reference coordinate** (in `float32` using Appendix A.4's exponential approximation) and scale the entire row; fallback panning uses double-precision point-source trim. LFE and LFE2 bypass position trim while remaining subject to declaration activity and Section 8 object gain.

---

## 7. ISF Basis Matrices

Intermediate Spatial Format (ISF) represents a sound field through multiple mutually correlated basis channels whose speaker weights may be negative (phase-inverted cancellation), precluding reduction to non-negative point panning.

### 7.1 Compressed Table Expansion

[Static ISF tables](../src/isf_tables.h) are loaded via [`isf_parameters.cpp`](../src/isf_parameters.cpp) into `IsfParameters`: `configs` indexes coefficient matrices and row maps by `isf_idx`, and `layouts` supplies per-computation-layout column descriptors.

For `isf_idx` $= 0, \ldots, 5$, row count $R$ is $4, 8, 10, 14, 15, 30$ (matching `num_isf_objects`). Given raw table $\mathbf{C} \in \mathbb{R}^{R \times 73}$ and two row maps $\mu_0(r), \mu_1(r)$ ($0 \le r < R$), initialize $\mathbf{U} \in \mathbb{R}^{R \times J_c}$ to zero and accumulate columns $l$ into the output speaker cursor $i$:

$$
U_{r,i} \leftarrow U_{r,i} + C_{\mu_a(r), l}, \qquad 0 \le r < R.
$$

Single columns use $a = 0$; paired columns apply $a = 0$ then $a = 1$, advancing through `output_ids`. Column groups run in order `floor_a`, `floor_b`, `height`; after each of the first two groups the cursor rewinds by two (clamped at 0) so overlapping contributions sum onto shared speakers. When an `additional` group is present, upper and zenith row blocks are cleared and rebuilt from it. Row segments partition sequentially by mid, upper, lower, and zenith counts.

For example, row 0 of configuration 0 ($R = 4$) expands to approximately $(0.52609062, 0.52609062)$ on 2.0 and, in internal 5.1 order, to

$$
(0.62431395,\ 0.62431395,\ 0.55179733,\ 0,\ -0.28909528,\ -0.28909528).
$$

These entries are fully reproduced from [`isf_tables.h`](../src/isf_tables.h), though the design derivation of the underlying 73-column tables cannot be inferred from speaker coordinates alone. Because mid-programme warp changes can alter $J_c$ (e.g., 6 vs. 8 columns), matrix caches key on both computation layout and `isf_idx`.

### 7.2 Row Extraction and ISF Trim

With $D_{\mathrm{bed}}$ preceding Bed declarations, declaration $d$ selects row $r = d - D_{\mathrm{bed}}$, setting $\mathbf{p}_ d = (U_{r,:})^\mathsf{T} \in \mathbb{R}^{J_c}$. Letting $A_{\mathrm{isf}}$ (in dB) be the final target layout's ISF trim, the first $R_m$ mid-layer rows weight attenuation by cyclic row distance:

$$
d_r = \min(r, R_m - r), \qquad
\eta_r = \left[\frac{d_r - \max(R_m / 6, 1)}{R_m / 9}\right]_0^1,
$$

while remaining rows take $\eta_r = 1$. If `global_trim_mode = 1` or the declaration bypasses trim, $\gamma_d = 1$; otherwise $\gamma_d = E(0.1660964\thinspace A_{\mathrm{isf}} \eta_r)$ using Appendix A.4's `float32` $2^x$ approximation (with $0.1660964 \approx \log_2(10)/20$). ISF trim depends strictly on the raw global trim mode and declaration bypass, not on `carries_trim` or explicit three-band levels.

---

## 8. Surround Downmix Matrices and Block Targets

Every active declaration now holds a $J_c$-dimensional panning vector $\mathbf{p}_ d$ and trim scalar $\gamma_d$. Define the folding matrix $\mathbf{F} \in \mathbb{R}^{J \times J_c}$ mapping computation speakers to target speakers: $\mathbf{F} = \mathbf{I}_ J$ under warp 0, warp 1, and all layouts outside the 4.0/5.1 family; warp 2 and warp 3 fold the four intermediate surrounds $\mathbf{p}_ s = (p_{\mathrm{Ls}}, p_{\mathrm{Rs}}, p_{\mathrm{Lrs}}, p_{\mathrm{Rrs}})^\mathsf{T} \in \mathbb{R}^4$ to the target surround pair $(p'_L, p'_R)^\mathsf{T}$ (written to rear left/right on 4.0) while passing front, LFE, and height channels unchanged.

### 8.1 Warp 2: PLIIx Surround Downmix

Rear surrounds distribute asymmetrically across both same-side ($\sqrt{3}/2$) and opposite-side ($1/2$) surrounds while side surrounds pass unchanged:

$$
\begin{bmatrix}
p'_L\\
p'_R
\end{bmatrix}
=
\begin{bmatrix}
1 & 0 & \sqrt{3}/2 & 1/2\\
0 & 1 & 1/2 & \sqrt{3}/2
\end{bmatrix}
\mathbf{p}_s.
$$

A unit left-rear input gives $(\sqrt{3}/2, 1/2)$ with squared sum $3/4 + 1/4 = 1$, though power conservation alone does not uniquely determine this coefficient pair.

### 8.2 Warp 3: Standard (Lo/Ro) Surround Downmix

Each rear surround sums exclusively into its same-side surround with no cross-channel term:

$$
\begin{bmatrix}
p'_L\\
p'_R
\end{bmatrix}
=
\begin{bmatrix}
1 & 0 & 1 & 0\\
0 & 1 & 0 & 1
\end{bmatrix}
\mathbf{p}_s
=
\begin{bmatrix}
p_{\mathrm{Ls}} + p_{\mathrm{Lrs}}\\
p_{\mathrm{Rs}} + p_{\mathrm{Rrs}}
\end{bmatrix}.
$$

When side and rear surrounds are simultaneously active, squaring the sum introduces the positive cross term $2 p_{\mathrm{Ls}} p_{\mathrm{Lrs}}$. Both downmixes sum linear amplitudes without subsequent normalization, so effective channel gains can exceed 1 (Section 10.3).

### 8.3 Block Target Matrix

Object amplitude `gain_q` uses Q12 scaling ($2^{12} = 4096 \leftrightarrow 1$, $2048 \leftrightarrow 0.5$). Entry $(d, j)$ of block $b$'s target matrix $\mathbf{T}^{(b)} \in \mathbb{R}^{D \times J}$ is

$$
T^{(b)}_{d,j} =
\begin{cases}
0, & \text{declaration inactive},\\
\displaystyle\frac{q_{g,d}^{(b)}}{4096}\thinspace\gamma_d
\sum_{i=0}^{J_c - 1} F_{j,i}\thinspace p_{d,i}, & \text{declaration active},
\end{cases}
$$

where $q_{g,d}^{(b)}$ is `gain_q` for declaration $d$ in block $b$ (block superscripts on $\gamma_d, \mathbf{p}_d$ suppressed). Deactivation sets a zero **target** that ramps smoothly to zero when a non-zero ramp duration is given. Trim and object gain are baked into $\mathbf{T}^{(b)}$ and never reapplied during sample-wise mixing.

---

## 9. Temporal Scheduling and Element-Wise Gain Ramps

### 9.1 Control-Block Alignment and Legacy Scheduling Difference

Let $P$ be the frame's starting sample index, $B = 32$ the control-block length, and $\phi = P \bmod B$ the intra-block phase at frame start. Rounding a non-negative offset $x$ to the nearest control block (ties to the earlier block) gives

$$
R(x) = \left\lfloor\frac{x + 15}{32}\right\rfloor,
$$

matching the [common timing model](../../../docs/object-audio.en.md) via $A(x) = 32 R(x)$.

Let $\delta_m$ be the caller's metadata offset (defaulting to the frame's `object_delay_samples`), $e$ be `Scene::sample_offset`, and $o_b$ be `blocks[b].block_offset_samples` (all in samples). The renderer accepts the scene and updates declaration mappings at local block $R(\phi + \delta_m)$, and schedules block $b$ at control block $k_b$ (global sample $\widehat{P}_b$):

$$
k_b = R(\phi + \delta_m + e + o_b), \qquad
\widehat{P}_b = P - \phi + 32 k_b.
$$

For a standard first JOC frame ($P = e = o_b = 0, \delta_m = 1473$), $k_b = 46$ and $\widehat{P}_b = 1472$; only the gain transition shifts, never the PCM waveforms.

**Departure from raw event time (unconfirmed legacy behavior).** In the common model, $o_b$ already includes $e$, making raw event time $P + W + o_b$ (with $W =$ `outer_offset`). This legacy speaker path ignores $W$ and adds $e$ a second time: e.g., $P = 0, W = 64, e = o_b = 32, \delta_m = 0$ places the common event at sample 96 but the speaker target at sample 64. The original rationale for this behavior is unconfirmed; custom callers may set $e = 0$ and place the relative offset solely in $o_b$. Other consumers continue to honor the raw event contract.

Boundary rules:

- Targets within a frame sort by $k_b$; multiple targets in the same control block apply in declaration order without intervening audio, with immediate updates resetting the starting gain for any subsequent ramp.
- Targets aligned prior to a short frame's start affect only unemitted samples; targets beyond the frame end commit sequentially to the ramp state at frame end so the next frame inherits the final state (pending wait durations are not carried forward individually). Thus frames carrying metadata should not be arbitrarily re-chunked.
- Frames without scene updates continue existing ramps. Before the first target arrives, all full-band gains are zero while plane 0 passes directly to LFE if present in the layout. Changes in declaration count or plane mapping reset gain and ramp state to zero.

### 9.2 Element-Wise Linear Ramp Interpolation

For one matrix entry with starting gain $g_0$, new target $g_1$, and `ramp_duration_samples` $D_r$, let $K = R(D_r)$. If $K = 0$ or $|g_1 - g_0| < 10^{-4}$, the gain jumps immediately to $g_1$. Otherwise it reaches $g_1$ after $K$ full control blocks with per-block step $\Delta = (g_1 - g_0) / K$:

$$
g[m, r] = g_0 + \left(m + \frac{r}{32}\right)\Delta, \qquad 0 \le m < K,\quad 0 \le r < 32.
$$

Sample 31 trails the next block start by $\Delta/32$; the implementation accumulates per block and assigns $g_1$ exactly on completion to eliminate rounding drift. Mid-ramp updates recompute $\Delta$ from the current block start; partial control blocks at frame boundaries preserve $r$ across frames.

**Worked example.** Ramping 0 to 1 over $D_r = 64$ ($K = 2, \Delta = 0.5$) yields gains $0, 31/64, 1/2, 63/64, 1$ at samples $0, 31, 32, 63, 64$. Splitting 96 samples into chunks of 13, 29, and 54 (metadata on the first chunk only) reproduces the identical ramp. Applying this rule independently to all $D \times J$ entries forms $\mathbf{G}[n] \in \mathbb{R}^{D \times J}$—interpolation occurs in gain space rather than re-panning a 3D trajectory.

---

## 10. Sample-Wise Mixing, Channel Permutation, and Worked Examples

Let $\pi(k)$ map interleaved output channel $k$ ($0 \le k < J$) to its internal speaker index. Each sample instant computes

$$
Y_{n,k} = \sum_{d=0}^{D-1} X_{s(d), n}\thinspace G_{d, \pi(k)}[n], \qquad
\text{pcm}[nJ + k] = Y_{n,k},
$$

treating missing planes as zero, promoting `float32` inputs to `float64`, and summing in declaration order. For 7.1 (internal order L, R, C, LFE, Ls, Rs, Lrs, Rrs), $\pi = (0, 1, 2, 3, 6, 7, 4, 5)$, placing Ls at zero-based output index 6 (full table in [Output and channel order](../README.en.md#output-and-channel-order)). No limiting is applied; amplitudes may exceed unity, leaving WAV formatting and quantization to the caller.

### 10.1 Example 1: Front-Left Object Under Warp 1 (5.1)

Take one active dynamic object at $(q_x, q_y, q_z) = (0, 4096, 0)$, unity gain (`gain_q = 4096`), zero size/divergence, zone 0, automatic trim, zero ramp, and unit input sample:

1. $(u, v, w) = (0, 1/8, 0)$; warp 1 sets $v_f = 1/4$ while trim keeps $v_t = 1/8$.
2. On the left wall ($u = 0$), only L ($v = 0$) and Ls ($v = 32767/32768$) are active, with $\lambda = 8192/32767$.
3. Uncompensated equal-power gains are $\cos(\pi\lambda/2)$ and $\sin(\pi\lambda/2)$.
4. Automatic 5.1 trim ($A_L = -3\thinspace\mathrm{dB}$) scaled by $(1/8)/0.6$ yields $-0.625\thinspace\mathrm{dB}$, so $\gamma = 10^{-0.625/20}$.
5. With $\mathbf{F} = \mathbf{I}_6$ and default JOC offset $\delta_m = 1473$, sample $n = 1472$ evaluates to

$$
Y_{1472,:} \approx (0.8597321942,\ 0,\ 0,\ 0,\ 0.3561248062,\ 0).
$$

Scaling the input to 0.25 scales both non-zero outputs by $1/4$; mistakenly evaluating trim at the warped $v_f = 1/4$ would apply $-1.25\thinspace\mathrm{dB}$ instead.

### 10.2 Example 2: Left-Rear Object Under Warp 2 PLIIx Downmix (5.1)

Keeping the 5.1 target, unit input, and automatic trim of Section 10.1, set $q_y = 24576$ ($v = 0.75$). Warp 2 pans on the intermediate 7.1 layout between Ls ($16384/32768$) and Lrs ($32767/32768$):

$$
\lambda = \frac{24576 - 16384}{32767 - 16384} = \frac{8192}{16383}, \qquad
c = \cos\left(\frac{\pi\lambda}{2}\right), \qquad
s = \sin\left(\frac{\pi\lambda}{2}\right).
$$

With $\mathbf{p}_s = (c, 0, s, 0)^\mathsf{T}$ and full 5.1 trim $\gamma = 10^{-3/20}$, Section 8.1 gives

$$
\begin{aligned}
Y_{\mathrm{Ls}} &= \gamma(c + \sqrt{3}\thinspace s / 2) \approx 0.9341165329,\\
Y_{\mathrm{Rs}} &= \gamma\thinspace s / 2 \approx 0.2503086313.
\end{aligned}
$$

The non-zero right-surround output arises entirely from the PLIIx cross-feed of Lrs.

### 10.3 Example 3: Warp 3 Same-Side Downmix and Four-Mode Comparison (5.1)

Switching Section 10.2 to warp 3 (same intermediate layout, $\mathbf{p}_s$, and $\gamma$) and applying Section 8.2 gives

$$
Y_{\mathrm{Ls}} = \gamma(c + s) \approx 1.0011865286, \qquad
Y_{\mathrm{Rs}} = 0.
$$

Because $c, s \approx 1/\sqrt{2}$, linear summation approaches $\sqrt{2}$, requiring $-20\log_{10}\sqrt{2} \approx -3.0103\thinspace\mathrm{dB}$ to cancel; the $-3\thinspace\mathrm{dB}$ trim leaves $Y_{\mathrm{Ls}}$ slightly above unity. Comparing all four modes at the same sample (R, C, LFE are zero throughout):

| Mode | L | Ls | Rs |
|---|---:|---:|---:|
| warp 0 (direct) | 0.2708956067 | 0.6540663605 | 0 |
| warp 1 (Y-axis stretch) | 0 | 0.7079457844 | 0 |
| warp 2 (PLIIx downmix) | 0 | 0.9341165329 | 0.2503086313 |
| warp 3 (Standard Lo/Ro downmix) | 0 | 1.0011865286 | 0 |

All four rows match impulse measurements from `dekophony::dolby_equal_power::Renderer`. In [core integration tests](../../../tests/test_core.cpp), `test_speaker_frame_trim_events` checks Sections 10.1–10.2 and `test_speaker_surround_fold` compares both downmixes; [standalone unit tests](../tests/test_speaker_renderer.cpp) additionally verify scheduling boundaries, channel permutation, cross-chunk ramps, and ISF layout switching.

---

## Appendix A. Source-Size Diffusion Kernel

### A.1 Separable 1D Lookup Tables and Power-Sum Construction

Aggregating non-negative virtual-point weights via $\bigl(\sum_k a_k^m\bigr)^{1/m}$ emphasizes stronger components as $m$ grows. The implementation combines separable 1D tables, Chebyshev corner interpolation, and room-wall boundary terms in `float32`.

For axis $a \in \lbrace x, y, z \rbrace$, let $p_{a,i}(q)$ be speaker $i$'s single-axis factor at coordinate $q$ (intra-row gain for $x$, row weight for $y$, layer cosine/sine weight for $z$, unmultiplied by other axes; lateral/depth progress above 0.5 swaps sine/cosine via complementary angle to reduce endpoint error). Grid dimensions are:

| Axis $a$ | Virtual points $K_a$ | Center knots $P_a$ | Center knot $c_j$ |
|---|---:|---:|---|
| $x, y$ | 20 | 35 | $j / 34$ |
| $z$ | 8 | 4 | $j / 3$ |

With $q_k = k / (K_a - 1)$ ($0 \le k < K_a$), $c_j = j / (P_a - 1)$ ($0 \le j < P_a$), and 20 size knots $t_l = 0.036842104\thinspace l$ ($0 \le l < 20$), the exponent is

$$
m(t) =
\begin{cases}
6, & t \le 0.125,\\
6.869565 - 6.956522t, & t > 0.125.
\end{cases}
$$

For center $c$, virtual point $q$, and $\xi = (q - c) / (4t)$, weight $W_a(q; c, t)$ is zero when $t < 0.000025$ or $|q - c| > 4t$, and otherwise

$$
W_a(q; c, t) = E\bigl(-0.6328125 \cdot 26.575424\thinspace\xi^4\bigr)
\begin{cases}
\cos(4 \cdot 0.34147748\thinspace q), & a = z,\\
1, & a = x, y,
\end{cases}
$$

with $E$ and $\mathcal{P}$ defined in Appendix A.4. Precomputed table entries are

$$
L_{a,i}[j, l] = \sum_{k=0}^{K_a - 1} \mathcal{P}\bigl(p_{a,i}(q_k) W_a(q_k; c_j, t_l),\ m(t_l)\bigr).
$$

Because same-layer speakers share height factors, the $z$-table stores one column per layer. Although $\sum_{k,l} (a_k b_l)^m = (\sum_k a_k^m)(\sum_l b_l^m)$ motivates separable summation, subsequent knot interpolation and wall terms prevent reducing the final kernel to a continuous integral.

### A.2 Neighbor-Knot Lookup

For query $\mathbf{r}$ and width $t$, locate lower knots $(j, l)$ with fractional offsets $\alpha = (r_a - c_j)/(c_{j+1} - c_j)$ and $\beta = (t - t_l)/(t_{l+1} - t_l)$ (clamped at table end with zero offset). Over the four corners $(u, v) \in \lbrace 0, 1 \rbrace^2$, Chebyshev weights yield

$$
w_{uv} = 1 - \max(|\alpha - u|, |\beta - v|), \qquad
A_{a,i} = \frac{\sum_{u,v} w_{uv}\thinspace L_{a,i}[j + u, l + v]}{\sum_{u,v} w_{uv}}.
$$

For $(\alpha, \beta) = (0.25, 0.5)$, raw weights $(0.5, 0.25, 0.5, 0.25)$ normalize to $(1/3, 1/6, 1/3, 1/6)$ (distinct from standard bilinear weights $(3/8, 1/8, 3/8, 1/8)$).

### A.3 Interior Term, Boundary Compensation, and Synthesis

Denoting element-wise product by $\odot$ and single-precision normalization by $\mathcal{N}_{32}(\mathbf{v}) = \mathbf{v} / \max(\lVert\mathbf{v}\rVert_2, 10^{-5})$ (flushing squared sums or normalized components below $2^{-126}$ to zero), active dimensionality follows zone dimensionality when elevation is enabled and floor dimensionality (1D single-row, 2D multi-row) when disabled.

The interior vector multiplies active axes and normalizes (in 3D, $\mathbf{I} = \mathcal{N}_{32}(\mathbf{A}_x \odot \mathbf{A}_y \odot \mathbf{A}_z)$). In 1D, the kernel returns $S_i = \mathcal{P}(I_i, 1/m(t))$ directly. In 2D and 3D, boundary terms at endpoints $b \in \lbrace 0, 1 \rbrace$ compute

$$
E_{a,b,i} = \mathcal{P}\bigl(p_{a,i}(b)\thinspace W_a(b; r_a, t),\ m(t)\bigr),
$$

zeroing the weight prior to height-cosine multiplication if the approximate exponential's binary exponent falls outside $[-31, 1]$. All four horizontal walls ($x, y \in \lbrace 0, 1 \rbrace$) and only the ceiling ($z = 1$) contribute:

$$
\begin{aligned}
\mathbf{V} &= (\mathbf{E}_{x,0} + \mathbf{E}_{x,1}) \odot \mathbf{A}_y
              + (\mathbf{E}_{y,0} + \mathbf{E}_{y,1}) \odot \mathbf{A}_x,\\
\mathbf{E}_{\mathrm{wall}} &=
\begin{cases}
\mathcal{N}_{32}(\mathbf{V}), & \text{2D},\\
\mathcal{N}_{32}(\mathbf{V} \odot \mathbf{A}_z + \mathbf{E}_{z,1} \odot \mathbf{A}_x \odot \mathbf{A}_y), & \text{3D}.
\end{cases}
\end{aligned}
$$

Let $d$ be the minimum of $r_x, 1 - r_x, r_y, 1 - r_y$ (and $1 - r_z$ in 3D). Then

$$
\mu =
\begin{cases}
1, & t < 0.000025\text{ or }(d / 4 > t\text{ and }d / 4 > 0.05),\\
\dfrac{d}{4t}(5d)^2, & \text{otherwise},
\end{cases}
\qquad
S_i = \mathcal{P}\left(\frac{\mu I_i + E_{\mathrm{wall}, i}}{32},\ \frac{1}{m(t)}\right).
$$

Here $\mu$ is not clamped at 1 and $\mathbf{E}_{\mathrm{wall}}$ is not scaled by $1 - \mu$. Zone entries scatter back into $\mathbb{R}^{J_c}$ with zeros outside the zone. The width curve, quartic window, boundary weights, and divisor 32 are empirical kernel rules without a confirmed closed-form derivation.

### A.4 Single-Precision Approximate Exponential and Power

Writing $n = \lfloor x \rfloor$ and $f = x - n \in [0, 1)$,

$$
E(x) = 2^n\bigl(1 + 0.6862793 f + 0.25482178 f^2 + 0.058898926 f^3\bigr).
$$

For positive $x = r\thinspace 2^e$ with $1/2 \le r < 1$,

$$
\mathcal{P}(x, p) = E\bigl(p(4.0793457 r - 2.6931152 - 1.3862305 r^2 + e)\bigr),
$$

returning 0 when $|x| < 2^{-126}$. Bit-exact reproduction follows the single-precision rounding order in [`oamd_math.cpp`](../src/oamd_math.cpp).

---

## Appendix B. Multi-Speaker Bed Candidate Weight Tables

Let $a = 0.5011872053$, $b = 0.7079457641$, and $c = 0.3548133969$, using the reference IDs of Section 6.1. Each row initializes its own direct reference ID to 1 and all others to 0 before applying the overrides below.

**Height rules.** Each side has five front-to-back reference positions: left IDs 13, 15, 17, 19, 21 (right IDs add 1). Physical top-front and top-rear speakers typically match inner positions 2 and 4:

| Input label | Pos. 1 | Pos. 2 | Pos. 3 | Pos. 4 | Pos. 5 |
|---|---:|---:|---:|---:|---:|
| Top front | 1 | $b$ | $a$ | 0 | 0 |
| Top middle | $a$ | $b$ | 1 | $b$ | $a$ |
| Top rear | 0 | 0 | $a$ | $b$ | 1 |

Only same-side positions present in the computation layout are kept. Zero-based `bed_mask` bits for front, mid, and rear height are 8, 10, 12 (left) and 9, 11, 13 (right). When present in input, top-front reserves position 1 (else 2), top-middle reserves 3, and top-rear reserves 5 (else 4). Top-front may use 1, 2, and unreserved 3; top-rear may use 4, 5, and unreserved 3; top-middle may use 3 and any unreserved position. If a layout has only front and rear heights (no top-middle) and the side contains only a top-middle input, it falls back to point panning.

**Floor rules.** If `bed_mask & 0xC0` is non-zero, rear-present rows apply; otherwise side-only rows apply when `bed_mask & 0x30` is non-zero. Left-side overrides (as `Ref. ID` $\to$ raw weight):

| Mask condition | Left input | Weight overrides |
|---|---|---|
| Rear present | Ls | $4 \to 1,\ 25 \to b,\ 27 \to b$ |
| Rear present | Lrs | $6 \to 1,\ 8 \to c,\ 29 \to b,\ 31 \to b,\ 33 \to a$ |
| Side only | Ls | $4 \to 1$, $6 \to 0.53703177$, $8 \to 0.28840315$, $25 \to b$, $27 \to 0.81283051$, $29 \to 0.66069347$, $31 \to 0.43651584$, $33 \to c$ |

Right-side inputs add 1 to every reference ID above except rear-center ID 8. Whenever either mask group is non-zero and same-side front wide is undeclared, Ls or Rs also assigns weight $a$ to same-side front-wide reference ID 11 or 12. Restricting weights to available speakers and applying Section 6.2 determines normalization. Exact constants reside in [`oamd_math.cpp`](../src/oamd_math.cpp).
