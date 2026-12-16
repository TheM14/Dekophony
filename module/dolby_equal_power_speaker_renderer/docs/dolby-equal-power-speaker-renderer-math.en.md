# Dolby Equal-Power Speaker Renderer mathematics

[Full derivation in Chinese](dolby-equal-power-speaker-renderer-math.md) · [Layouts and interface](dolby-equal-power-speaker-renderer.md) · [Signal chain](../../../docs/math.en.md)

The renderer turns each scene declaration into a set of gains, one per output speaker. At every sample it multiplies the associated waveform by those gains and adds the results across declarations. The scene supplies targets at discrete times. Interpolation makes the gains move between targets. The algorithm below starts with a single active point source and then introduces calibration, surround downmix and timing.

## 1. From the scene to room coordinates

The [object frame](../../../docs/object-audio.md) carries $M$ full-band waveforms and one reserved low-frequency effects (LFE) plane. The scene can include its own LFE declaration. Skip LFE and LFE2 when matching the remaining declarations to planes 1 through $M$. Keep inactive declarations in the mapping.

The scene stores signed or unsigned Q15 coordinates. For a dynamic source define

$$
u=q_x/32768,\qquad v=q_y/32768,\qquad
w=\begin{cases}\max(0,q_z/32768),&\text{elevation enabled},\\0,&\text{otherwise}.\end{cases}
$$

Here $u$ increases to the right, $v$ towards the rear, and $w$ upwards. For example the default $(16384,0,0)$ is at the front center. The positive endpoint is $32767/32768$. The ADM grid has a different origin and a forward-positive longitudinal axis. The speaker calculation uses the Q15 values directly.

## 2. Equal-power panning

### 2.1 One-dimensional interpolation

Let adjacent speaker coordinates be $a_0 < a_1$ and object position be $a$. The normalized position is

$$
\tau=\frac{a-a_0}{a_1-a_0}.
$$

Gains inside the interval are

$$
g_0(\tau)=\cos\left(\frac\pi2\tau\right),
\qquad
g_1(\tau)=\sin\left(\frac\pi2\tau\right),
$$

and satisfy

$$
g_0^2(\tau)+g_1^2(\tau)=1.
$$

Object positions outside the interval are clamped to the nearest endpoint.

### 2.2 Two-dimensional regions


Each row first produces its own horizontal gain vector $\mathbf h_r(u)$. Between rows $r_0$ and $r_1$ the same interpolation rule gives the row weights $a_0,a_1$.

$$
\eta=\frac{v-v_{r_0}}{v_{r_1}-v_{r_0}},
$$

$$
a_0=\cos\left(\frac\pi2\eta\right),
\qquad
a_1=\sin\left(\frac\pi2\eta\right).
$$

Extend both row vectors with zeros outside their rows. Their disjoint supports make the cross term vanish when squaring the norm,

$$
\mathbf G_{\mathrm{2D}}=a_0\mathbf h_{r_0}(u)+a_1\mathbf h_{r_1}(u),
\qquad \|\mathbf G_{\mathrm{2D}}\|_2^2=a_0^2+a_1^2=1.
$$

Only warp 1 on a 4.0, 5.1, 5.1.2 or 5.1.4 target stretches floor Y before panning.
Since $0\le v\le1$, the mapping is

$$
v_{\mathrm{floor}}=\min(2v,1).
$$

All other cases use $v_{\mathrm{floor}}=v$. Height panning and position compensation
start from the original $v$. Warp 2 and warp 3 preserve Y and apply the PLIIx and
Standard (Lo/Ro) downmixes in §4.5, respectively. Balance follows coordinate
selection. The initial mode defaults to 0 and the CLI provides no override.

### 2.3 Height layer

For a region with two layers, calculate floor and height gains separately and repeat the same interpolation across height.

$$
\mathbf G_{\mathrm{point}}(u,v,w)=
\cos\left(\frac\pi2w\right)\mathbf G_f
+
\sin\left(\frac\pi2w\right)\mathbf G_h.
$$

With unit vectors on disjoint sets of speakers the squared norm is again $\cos^2(\pi w/2)+\sin^2(\pi w/2)=1$. A single layer takes the full weight. Trim, downmix and coherent addition of different sources can change the resulting level.

## 3. Layout-dependent position compensation

Automatic trim computes a position-dependent gain per object. Disabled trim uses unity. Explicit trim uses §4.2 without multiplying automatic compensation again.

Let $N_h$ be the number of relevant height speakers and $N_f$ the number of relevant side and rear surround speakers. Define

$$
H=\min\left(\frac{N_h}{4},1\right),
\qquad
F=\min\left(\frac{N_f}{4},1\right).
$$

Maximum position compensation is

$$
A_{\max}=
-\max\left(4.5-1.5H-3F,0\right)
\quad\text{dB}.
$$

Longitudinal and height weights are

$$
p_v=\mathrm{clamp}\left(\frac v{0.6},0,1\right),
$$

$$
p_w=\mathrm{clamp}\left(\frac{w-0.2}{0.8},0,1\right),
$$

$$
p=\mathrm{clamp}(p_v+p_w,0,1).
$$

The linear compensation gain is

$$
G_{\mathrm{pos}}=10^{A_{\max}p/20}.
$$

For an active point source of decoded linear gain $G_{\mathrm{object}}=q_g/4096$, the target is

$$
\mathbf G_{\mathrm{target}}=
G_{\mathrm{object}}
G_{\mathrm{pos}}
\mathbf G_{\mathrm{point}}.
$$

## 4. OAMD trim and front-back balance

### 4.1 Configuration selection

The OAMD trim element splits a programme's calibration data into nine
configurations, chosen by the target layout's surround count $N_f$ and height speaker count $N_h$. The configuration index is zero-based.

$$
\kappa_f(N)=
\begin{cases}
0, & N=0,\\
1, & N \in \lbrace 2, 3 \rbrace,\\
2, & \text{otherwise},
\end{cases}
\qquad
\kappa_h(N)=
\begin{cases}
0, & N=0,\\
1, & N=2,\\
2, & \text{otherwise}.
\end{cases}
$$

$$
c_{\mathrm{trim}}=\kappa_f(N_f)+3\,\kappa_h(N_h).
$$


The [layout table](../src/speaker_layout_lookup.cpp) enables dynamic-object and Bed trim on eight layouts, 2.0, 3.1, 4.0, 5.1, 6.0, 7.1, 5.1.2 and 5.1.4. The remaining 7.1.2, 7.1.4, 9.1.4 and 9.1.6 layouts use unity compensation and no balance for these sources. ISF basis signals have their own compensation rules.

| Parameter | Value or unit | Behavior |
|---|---|---|
| `warp_mode` | 0 / 1 / 2 / 3 | Direct rendering / floor Y stretching / PLIIx downmix / Standard (Lo/Ro) downmix |
| `global_trim_mode` | 0 / 1 / 2 | Automatic / disabled / per-layout configuration. Layouts with trim reject reserved value 3 |
| $T_s$, $T_h$ | dB | Explicit surround and height trim, with positive values treated as zero |
| $T_c$ | dB | Signed explicit centre trim |
| $b_{\mathrm{lis}}$, $b_{\mathrm{tb}}$ | $[-1,1]$, step $1/16$ | Listener-plane and overhead front-back balance |
| Per-object trim bypass | Boolean | Disables the object's balance and trim gain while retaining warp |

With global mode 2, the selected configuration's default or disabled flag
chooses automatic or disabled trim. A missing configuration uses automatic.
Otherwise its explicit parameters apply. Automatic uses §3, disabled uses
unity, and explicit uses §4.2. These modes are mutually exclusive.

With no initial trim, warp defaults to 0. A missing update retains the previous controls. An explicit replacement applies to newly computed targets. It does not recalculate an existing target matrix.

### 4.2 Per-object levels

For an unsnapped point source let $y_t$ be the original depth after balance and set $z=w$. The explicit trim weights are

$$
a_s=\mathrm{clamp}(2y_t,0,1)(1-z),\quad a_h=z,
$$

$$
a_c=1-\mathrm{clamp}\bigl(10\max(|z|-0.05,y_t-0.05,|u-0.5|-0.05),0,1\bigr).
$$

Explicit trim uses

$$
D=a_s\min(T_s,0)+a_h\min(T_h,0)+a_cT_c,\qquad g_t=10^{D/20}.
$$

The scalar multiplies the object's whole panning vector before accumulation.

LFE bypasses position trim. Its declaration still controls activity and gain.

### 4.3 Front-back balance

For listener and overhead balance $b\in[-1,1]$, take $n=\operatorname{roundEven}(16\lvert b\rvert)$ (nearest integer, ties to even) and $s=n/18$. The displacement grows linearly from each fixed wall margin towards the center,

$$
B_b(y)=y+\operatorname{sgn}(b)\,s\max(0,\min(y-0.05,0.95-y)).
$$

The slopes in the central interval are $1+s$ and $1-s$ in one order or the other. Both remain positive. For $b=1$ the center moves from 0.5 to 0.9. Blend the two balance maps using the source height,

$$
B_z(y)=(1-z)B_{b_{\mathrm{lis}}}(y)+z B_{b_{\mathrm{tb}}}(y).
$$

### 4.4 Where it is applied

With $y=v$ and $W$ the floor warp of §2.2, direct point rendering uses three coordinates,

$$
y_f=B_z(W(y)),\qquad y_h=B_z(y),\qquad y_t=B_z(y).
$$

Floor and height panning use $y_f$ and $y_h$. Trim evaluation uses $y_t$. The final gain is

$$
g_{o,c}=G_{\mathrm{object}}\,g_t(u,y_t,z)\,P_c(u,y_f,y_h,z).
$$


Warp precedes balance. Balance requires explicit trim without object bypass. Warp remains independent of trim and bypass.

### 4.5 Surround downmix in warp 2 and warp 3

For a 4.0, 5.1, 5.1.2 or 5.1.4 target, panning first uses a 6.0, 7.1, 7.1.2 or
7.1.4 intermediate layout, respectively. Warp 2 uses PLIIx to distribute each rear
to both surrounds. Warp 3 uses Standard (Lo/Ro) to add each rear to its own side.
Other layouts render directly. See the [worked example in section 10](dolby-equal-power-speaker-renderer-math.md)
for a comparison of all four modes with the same input.

The intermediate layout changes speaker geometry and panning only. The trim
configuration, both balance layers and the maximum automatic position
compensation remain those of the final target. For example, 5.1.2 uses
configuration 4 and a maximum compensation of $-2.25$ dB even when its
intermediate layout is 7.1.2. With separate side and rear pairs in the
intermediate layout, floor Y is not doubled. Balance and per-object trim
are evaluated during intermediate rendering.

Let $L_s$, $R_s$, $L_{rs}$ and $R_{rs}$ denote the intermediate surround gains.
The downmix gives the target surround gains $L_s'$ and $R_s'$.

$$
L_s' = L_s + a L_{rs} + b R_{rs}, \qquad
R_s' = R_s + b L_{rs} + a R_{rs}.
$$

| Mode | $a$ | $b$ |
|---|---|---|
| 2: PLIIx | $\sqrt{3}/2$ | $1/2$ |
| 3: Standard (Lo/Ro) | $1$ | $0$ |

Both matrices add linear amplitudes without normalizing the result. Shared front,
height and LFE gains pass through unchanged. For dynamic objects, the renderer
applies balance, pans in the intermediate layout and downmixes the surround gains.
Multiplying the resulting vector by the compensation and object gain gives the
ramp target in §5. Per-object bypass disables balance and compensation while
retaining the surround downmix.


All four modes belong to this implementation. The original source trajectories remain available to other consumers.

## 5. OAMD timing and gain ramps

Let $s_{\rm frame}$ be the frame PTS, $s_{\rm outer}$ the payload offset and $s_{\rm OAMD}$ the element offset, all in samples per channel. The stored block offset includes the element offset plus 32 times the block factor $f_{\rm block}$. The raw event time is

$$
s_{\mathrm{coded}}=
s_{\mathrm{frame}}
+s_{\mathrm{outer}}
+s_{\mathrm{OAMD}}
+32f_{\mathrm{block}}.
$$

The speaker path uses its own offset $d_{\rm spk}$ (1473 by default for JOC). It omits the outer offset and counts the element offset twice. Before the frame-end handling in [section 9](dolby-equal-power-speaker-renderer-math.md), its grid position with $B=32$ is

$$
s_{\rm spk}=s_{\rm frame}+d_{\rm spk}+2s_{\rm OAMD}+32f_{\rm block}.
$$

$$
\widehat s=
B\left\lfloor
\frac{s_{\rm spk}+B/2-1}{B}
\right\rfloor.
$$

For frame-aligned updates, `align32(1473)=1472`. The default metadata offset covers a 256-sample initial offset when present in the decoded PCM and 1217 samples of reconstruction delay. See [section 11.2 of the reconstruction guide](../../joc_rebuilder/docs/joc-rebuilder-math.md).

For ramp duration $D$ in samples, the number of blocks is

$$
K=
\left\lfloor
\frac{D+B/2-1}{B}
\right\rfloor.
$$

For $K=0$ or $\lvert g_{\rm target}-g_{\rm start}\rvert<10^{-4}$ the target is immediate. Otherwise divide the change into $K$ equal steps of $B$ samples each. Block $m$ starts at $g_{\rm start}+m\Delta g$. For $0\le m<K$ and $0\le r<B$ this gives

$$
\Delta g=(g_{\rm target}-g_{\rm start})/K,\qquad
g[m,r]=g_{\rm start}+(m+r/B)\Delta g.
$$

At a frame boundary, pending targets beyond the end of the frame are applied in order to the ramp state. The next frame inherits that state. With no scene update a partial control block continues at the existing phase.

## 6. Final speaker mix

Let $s(d)$ map each scene declaration to its PCM plane, and let $\pi(k)$ map an output channel to the internal speaker ID. For $D$ declarations and interpolated gain matrix $G[n]$, the scene mix is

$$
y_k[n]=\sum_{d=0}^{D-1}x_{s(d)}[n]G_{d,\pi(k)}[n].
$$

A declared LFE uses plane 0 and its own gain and activity. Layouts without LFE omit this contribution. The [interface guide](dolby-equal-power-speaker-renderer.md) lists the interleaved output order.

The C++ renderer returns interleaved floating-point samples. The file writer defaults to float32. If a rendered WAV is written as int24, its [packing rule](../../../core/foundation/pcm24.h) for a finite float32 sample $y[n]$ is

$$
y_{24}[n]=
\mathrm{trunc}\left(
8388607\,\mathrm{clip}(y[n],-1,1)
\right).
$$

The product is evaluated in float32 before truncation towards zero. The separate [master exporter](../../atmos_master_exporter/docs/object-export.md) uses its own programme-wide peak check.

## 7. Other scene attributes

[OAMD parsing](../../oamd/docs/oamd-parser.md) expands per-block inheritance, delta-coded fields and high-precision coordinates before rendering. Active declarations scale their target row by $q_g/4096$. Inactive declarations have a zero target. For the remaining cases see the [full derivation](dolby-equal-power-speaker-renderer-math.md).

- Sections 2–4 cover region selection, snapping to a speaker, divergence and the [size kernel](../src/oamd_math.cpp). The normal renderer has no size budget limit.
- Section 6 derives [Bed routing](../src/bed_routing.cpp) from labels, distribution flags and fallback positions.
- Section 7 explains the [ISF matrices](../src/isf_tables.h). Row $r$ distributes basis signal $t_r$ across speakers. With all gains at unity the column of speaker samples is $U^{\mathsf T}\mathbf t$ for matrix $U$ and basis vector $\mathbf t$.
- Sections 8–10 show the downmix, final output permutation and worked examples.
