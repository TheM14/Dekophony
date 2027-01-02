# Mathematical Model of the Rosella Binaural Renderer

[中文](rosella-binaural-math.md) · [Module & build](../README.en.md) · [C++ & C interfaces](../README.en.md#c-interface) · [Object audio](../../../docs/object-audio.en.md)

Delivering an identical dry monophonic signal to both ears leaves the listener unable to resolve source azimuth, elevation, or distance. In a physical acoustic environment, sound waves reach the left and right ears via paths of unequal length, scattering by the head and pinnae imparts direction-dependent magnitude and phase responses, and room boundaries introduce late reflections following the direct arrival. Binaural rendering synthesizes these direct-path spatial cues and room reflections directly into a stereo headphone signal.

Rosella accepts separated object waveforms, time-varying spatial coordinates, an independent low-frequency effects (LFE) plane, and a listener-supplied `.personalized_headphone` model. Each full-band object using a distance profile receives a direction-dependent pair of complex binaural gains in the hybrid subband domain. Objects rendered under the Mid and Far profiles also feed a distance-weighted send into the room model contained inside the same `.personalized_headphone` file, whereas the Near profile and LFE have zero room send. Direct and room contributions are summed per ear and synthesized back to stereo PCM without intermediate panning onto a virtual loudspeaker array.

To distinguish theoretical guarantees from implementation specifics, this document separates five categories of statements: **public specifications and data conventions** (sample rate, object-frame layout, common timing model), **mathematical derivations** (linear time-invariant filtering, complex modulation, spherical geometry, overlap-add convolution), **implementation conventions** (embedded filterbank tables, constants, branching rules, index permutations), **empirical measurements** (filterbank impulse delays and end-to-end verification), and **unconfirmed design rationales** (training objectives, empirical constant selection, and original table-fitting procedures).

---

## 1. Signal Discretization and Multi-Scale Timing

PCM represents each audio channel as a uniformly sampled real sequence at $F_s = 48000\thinspace\mathrm{Hz}$ (sample period $1/F_s\thinspace\mathrm{s}$). All indices are zero-based, and both pre-stream input history and internal filter states are initialized to zero.

| Symbol | Definition and domain | Time scale or range |
|---|---|---|
| $x_c[n] \in \mathbb{R}$ | Amplitude of input plane $c$ at global sample $n$ | $c = 0$ for LFE; $1 \le c \le M$ for full-band objects |
| $N, P \in \mathbb{Z}_{\ge 0}$ | Frame length per plane and starting timestamp (PTS) | Covers $[P, P+N)$; standard JOC frame $N = 1536$ (32 ms) |
| $t, p \in \mathbb{Z}_{\ge 0}$ | QMF timeslot index and intra-slot sample index ($n = 64t + p$) | $0 \le p < 64$; slot rate 750 Hz ($\approx 1.333\thinspace\mathrm{ms}$/slot) |
| $b \in \mathbb{Z}_{\ge 0}$ | Spatial position control-block index | 512 samples (8 slots, $\approx 10.67\thinspace\mathrm{ms}$) per block |
| $K \in \mathbb{Z}_{>0}$ | Number of timeslots per processing batch | Full batch 98304 samples (2.048 s), $K = 1536$ (192 blocks) |
| $k, h, e$ | QMF subband, hybrid subband, and ear index | $0 \le k < 64$, $0 \le h < 77$, $e \in \lbrace L, R \rbrace$ |

These four granularities serve distinct roles: the frame ($N$) is the caller's submission unit, the timeslot (64 samples) is the filterbank hop size, the control block (512 samples) sets the directional parameter update rate, and the batch ($K$ slots) governs when frequency-domain block convolution executes and emits output. Repartitioning a continuous input stream into different frame sizes does not reset the timeslot, control-block, or batch clocks.

### 1.1 System Architecture and Signal Flow

The diagram shows the filtered path for distance profiles and LFE. Section 2.3 describes per-object routing and the Off bypass.

![Rosella signal flow from object PCM through the direct and room paths to stereo output](figures/rosella-signal-flow.en.svg)

The remainder of this document follows the signal path in order. Section 2 establishes the block-start position $\mathbf{p}(512b)$ from scene metadata. Section 3 decomposes each input plane $x_c[n]$ into 77 complex hybrid subbands $X_{c,h}[t]$. Sections 4–6 transform position and model data into direct binaural gains $G_{c,e,h}[b]$ and room sends $s_c[b]$. Sections 7–9 combine direct sound with room convolution, synthesize stereo PCM, compensate startup latency, and drain the reverberation tail.

### 1.2 Linear Time-Invariant Filtering, HRTFs, and Subband Gains

For a fixed source and listener geometry, applying a unit impulse $\delta[n]$ ($\delta[0] = 1$, zero elsewhere) produces the ear-canal impulse response $a_e[m]$. Under linear time-invariance, an arbitrary input $x[n]$ yields the discrete convolution

$$
y_e[n] = \sum_{m \ge 0} a_e[m] x[n - m].
$$

Setting $j^2 = -1$ and driving the system with a complex exponential $x[n] = e^{j\omega n}$ at normalized angular frequency $\omega = 2\pi f / F_s$ (rad/sample, with $f$ in Hz) gives

$$
y_e[n] = e^{j\omega n}\underbrace{\sum_{m \ge 0} a_e[m] e^{-j\omega m}}_{H_e(\omega)}.
$$

A steady-state sinusoid is therefore modified by a single complex frequency response $H_e(\omega)$, whose modulus scales amplitude and whose argument shifts phase. The head-related transfer function (HRTF) characterizes this direction-dependent response for each ear. In particular, a pure delay of $d$ samples multiplies the spectrum by $e^{-j\omega d}$, so a fixed path-length difference induces a phase difference proportional to frequency. Interaural time differences (ITDs) and interaural level differences (ILDs) jointly support directional localization.

Rosella partitions the spectrum into 77 narrow hybrid subbands and approximates the direct HRTF within each band and control block by a single complex scalar gain, updated discretely at 512-sample boundaries as objects move. This narrowband piecewise-constant model cannot represent arbitrary intra-band response variation with one complex scalar; room reflections spanning many timeslots therefore require explicit per-band convolution memory.

---

## 2. Scene Declarations and Control-Block Position Timeline

### 2.1 Declaration-to-Plane Pairing and Coordinate Decoding

Following the [common object-audio model](../../../docs/object-audio.en.md), LFE and LFE2 entries are skipped in `Scene::objects`; entry $c - 1$ of the remaining zero-based list pairs with PCM plane $c$ ($1 \le c \le M$) wherever both exist. Pure-Bed programmes look up fixed coordinates from the [channel position table](../../../core/foundation/bed_channels.h). Active dynamic object blocks supply Q15 integers $(q_x, q_y, q_z)$. Set $q_z^+ = 0$ when elevation is disabled and $q_z^+ = \max(q_z, 0)$ when enabled. Denoting round-to-nearest-even by $\operatorname{rne}(\cdot)$, the implementation decodes valid coordinates onto a 62-step horizontal grid and a 15-step elevation grid:

$$
X = 2\frac{\operatorname{rne}(62 q_x / 32767)}{62} - 1, \qquad
Y = 1 - 2\frac{\operatorname{rne}(62 q_y / 32767)}{62}, \qquad
Z = \frac{\operatorname{rne}(15 q_z^+ / 32767)}{15}.
$$

Here $(X, Y, Z) \in [-1, 1]^2 \times [0, 1]$ are dimensionless room coordinates with $+X$ right, $+Y$ forward, and $+Z$ up; the default triple $(16384, 0, 0)$ maps to front center $(0, 1, 0)$. Inactive blocks, slots without new positions, and non-dynamic entries not recognized as fixed Beds retain their previous target coordinates. In Rosella, `not_active` only gates position updates—silence must be carried in the PCM waveform itself. Object `gain_q`, size, snap, speaker warp, and programme trim are not applied along this path.

### 2.2 Event Scheduling, Linear Ramps, and Control-Block Sampling

A single frame may carry multiple metadata blocks with distinct timestamps. Let $o$ denote `outer_offset`, $u$ denote `block_offset_samples` (which already includes the scene element offset), and $d$ denote `object_delay_samples`, all in samples per channel. The raw coded event time is $E = P + o + u$. After adding $d$, the event snaps to the nearest 32-sample boundary, breaking exact midpoint ties toward the earlier boundary:

$$
S = 32\left\lfloor\frac{E + d + 15}{32}\right\rfloor.
$$

Here $E$ and $S$ correspond to $t_b$ and $A(t_b + d)$ in the [common timing model](../../../docs/object-audio.en.md). Note that $b$ denotes 512-sample control blocks throughout this document, whereas the common timing model uses $b$ for scene metadata blocks; the two indices are independent. Filterbank latency is compensated separately at the output and must not be added to $S$.

When the first scene arrives, its first block is backfilled to sample 0, ignoring that block's offset and ramp duration; receiving the first scene after audio has already been processed fails. Programmes with no scene render at the origin $(0, 0, 0)$; slots declared in a scene without ever receiving coordinates start from the integer triple $(0, 0, 0)$, corresponding to $(-1, 1, 0)$.

Subsequent updates schedule a linear ramp only when an object's target changes. For previous target $\mathbf{p}_0 \in \mathbb{R}^3$, new target $\mathbf{p}_1 \in \mathbb{R}^3$, and ramp duration $D \ge 0$ samples, the trajectory for $D > 0$ is

$$
\mathbf{p}(n) = \mathbf{p}_0 + \min\bigl(1, \max(0, (n - S) / D)\bigr)(\mathbf{p}_1 - \mathbf{p}_0).
$$

When $D = 0$, $\mathbf{p}_1$ takes effect immediately at $S$. Events must arrive with non-decreasing $E$, ramps for the same object may not overlap, and a later zero-duration event at the same aligned time $S$ overwrites an earlier one. The renderer queries $\mathbf{p}(512b)$ once at each control-block boundary, holding that coordinate constant across all 8 timeslots of block $b$ as the input to Section 4.

**Worked example.** Suppose an object moves from $(0, 1, 0)$ to $(1, 1, 0)$ with $E = 1536$, $d = 1473$, and $D = 256$. Then $E + d = 3009$ aligns to $S = 3008$. At block start $n = 2560 < S$ the position remains $(0, 1, 0)$; at $n = 3072$ the ramp fraction is $(3072 - 3008)/256 = 1/4$, yielding $(0.25, 1, 0)$; at $n = 3584 \ge S + D$ the object has reached $(1, 1, 0)$. Thus 32-sample alignment defines the ramp onset, while HRTF evaluation occurs on the 512-sample control grid.

### 2.3 Per-object modes and filter state

Position ramps interpolate coordinates. A binaural mode selects a discrete signal path. With $E,d$ as defined in Section 2.2, an explicit command takes effect at input sample

$$
T(E)=
\begin{cases}
0,&E=0,\\
E+d,&E>0.
\end{cases}
$$

The initial command covers transform pre-roll. Each subsequent command applies from $T$ up to, but excluding, the next command. Each object holds its own last value, initially the configured profile (Mid by default). The last explicit command at a given sample wins. In the preceding example the position ramp starts at 3008, the mode changes at 3009, and the next position query occurs at 3072. The mode follows neither the ramp nor the position grid. The producer resolves [common modes and bitstream defaults](../../../docs/object-audio.en.md#per-object-binaural-modes).

Let $m_c[n]$ be the active mode of full-band object $c$ at sample $n$, one of Off, Near, Far and Mid. Before analysis, separate the signal by mode $r$ as

$$
x_{c,r}[n]=x_c[n]\thinspace\mathbf{1}_{m_c[n]=r},\qquad
\sum_r x_{c,r}[n]=x_c[n].
$$

The indicator is one when its condition holds and zero otherwise. Exactly one path receives each sample at its original amplitude and time. An analysis window in Section 3 can straddle a switch. Applying the new gain to the entire window would also affect earlier samples. Near, Far and Mid therefore analyze their respective $x_{c,r}$ independently, following the same spatial trajectory. A path receives zeros while another mode is active, preserving the filter history when the object returns to that mode. Section 7 sums the room sends. Previously injected energy continues to decay.

Rosella implements Off as dry equal-power stereo panning. Clamp the horizontal coordinate $X$ of the current control block to $[-1,1]$. Require the right and left power fractions to differ by $X$ and sum to one. Taking nonnegative square roots gives the amplitude gains and dry contribution

$$
g_L=\sqrt{(1-X)/2},\qquad g_R=\sqrt{(1+X)/2},\qquad
y^{\mathrm{dry}}_{c,e}[n]=g_e\thinspace x_{c,\mathrm{Off}}[n],\quad e\in\lbrace L,R\rbrace.
$$

At the center each ear receives $1/\sqrt{2}$ times the amplitude. Off bypasses directional filtering and adds no new room excitation. The dry signal is delayed by the filter-bank latency (961 samples for Public, 448 for Captured) and added to each synthesized ear signal before the common latency trim. This panning law is a Rosella design choice. The bitstream signals only the mode. LFE retains its fixed path.

---

## 3. 64-Band QMF Analysis and 77-Band Hybrid Decomposition

The analysis filterbank converts each real waveform into lower-rate complex subbands so directional gains and room convolution operate per band; the synthesis filterbank reconstructs time-domain audio. We retain the implementation's term quadrature mirror filterbank (QMF). Because a real signal's negative spectrum is the conjugate of its positive spectrum, independent spectral content at $F_s = 48000\thinspace\mathrm{Hz}$ spans $[0, 24000]\thinspace\mathrm{Hz}$. Uniformly dividing this range into 64 nominal bands yields a band spacing of $24000 / 64 = 375\thinspace\mathrm{Hz}$ and nominal center frequency $(k + 1/2) \times 375\thinspace\mathrm{Hz}$ for band $k$. Finite window length introduces transition-band overlap between adjacent bands. Each band outputs one complex value per 64 input samples, corresponding to a complex slot rate of $48000 / 64 = 750\thinspace\mathrm{Hz}$—375 Hz is the frequency spacing whereas 750 Hz is the temporal update rate. After low-frequency hybrid splitting, the 77 subbands are non-uniform in width.

Each input plane is analyzed independently; we omit plane index $c$ below and write $x_t[p] = x[64t + p]$ ($0 \le p < 64$). Both the Public and Captured filterbanks operate on the 10 most recent timeslots (640 samples, 576-sample overlap). Define the $L$-point discrete Fourier transform (DFT) as

$$
\mathcal{F}_L(v)_k = \sum_{p=0}^{L-1} v_p e^{-j2\pi kp / L}, \qquad 0 \le k < L.
$$

Its inverse negates the exponent and divides by $L$; implementations compute these sums via fast Fourier transforms (FFTs). The folding, phase rotations, and scaling factors below are defined by each filterbank's embedded tables.

### 3.1 Public 64-Band Analysis Matrix

Let $a_{p,\ell} \in \mathbb{R}$ ($0 \le p < 64$, $0 \le \ell < 10$) denote the $64 \times 10$ embedded `qmf_analysis` table. Polyphase accumulation groups samples at identical intra-slot index $p$ separated by 64 samples into odd-lag and even-lag real branches:

$$
O_p = \sum_{\ell \in \lbrace 1,3,5,7,9 \rbrace} a_{p,\ell} x_{t-\ell}[p], \qquad
E_p = \sum_{\ell \in \lbrace 0,2,4,6,8 \rbrace} a_{p,\ell} x_{t-\ell}[p].
$$

In a two-branch representation, multiply each branch by $e^{-j\pi p/128}$, append 64 zeros, take the first 64 bins of a 128-point DFT, then apply $e^{-j3\pi(k+1/2)/128}$. These phases combine into the $64 \times 64$ complex modulation matrix $\mathbf{T} \in \mathbb{C}^{64 \times 64}$.

$$
T_{k,p} = \exp\left[-\frac{j\pi}{128}\bigl((2k+1)p + 3(k + 1/2)\bigr)\right].
$$

The odd branch enters directly and the even branch is scaled by $j(-1)^k$. Organizing the 640-sample history by lag, the complete analysis operator is $\mathbf{A}_{\mathrm{QMF}} \in \mathbb{C}^{64 \times 640}$ with entries and output

$$
[\mathbf{A}_{\mathrm{QMF}}]_{k,64\ell+p} = T_{k,p} a_{p,\ell}
\begin{cases}
1, & \ell\text{ odd},\\
j(-1)^k, & \ell\text{ even},
\end{cases}
\qquad
Q_k[t] = \sum_{\ell=0}^{9}\sum_{p=0}^{63} [\mathbf{A}_{\mathrm{QMF}}]_{k,64\ell+p} x_{t-\ell}[p].
$$

The phase increment $(2k+1)\pi/128$ corresponds to the half-band-shifted center frequency $(k+1/2) \times 375\thinspace\mathrm{Hz}$. Since $O_p,E_p$ are real, the implementation packs the two branches of each channel and slot into one 64-point complex FFT.

$$
Z_m=\mathcal{F}_{64}\!\left((O_p+jE_p)e^{-j\pi p/128}\right)_m,\qquad
R_k=e^{-j3\pi(k+1/2)/128}.
$$

$$
Q_{2m}[t]=R_{2m} Z_m,\qquad
Q_{2m+1}[t]=R_{2m+1}\overline{Z_{63-m}},\qquad 0\le m<32.
$$

Even bands have a phase term proportional to $(4m+1)p$. Conjugating bin $63-m$ changes $jE_p$ to $-jE_p$ and yields $e^{-j\pi(4m+3)p/128}$ for the combined pre-rotation and DFT factor, exactly the odd-band term. The identity depends only on the analysis modulation. The new butterfly order can change the last bits of the double-precision results. If the two results straddle a quantization boundary, the exported 24-bit sample can also differ.

### 3.2 Captured 64-Band Analysis

The Captured path uses an asymmetric 640-tap prototype $P_{p,a} \in \mathbb{R}$ and complex rotation $R_p \in \mathbb{C}$ from `kPrototype` and `kRotation`, with taps $a = 0, \ldots, 9$ ordered oldest-to-newest and sign factor $\sigma_a = (-1)^{\lfloor a/2 \rfloor}$ flipping every two taps:

$$
u_{p,a} = \tfrac{1}{2}\sigma_a P_{p,a} x_{t-9+a}[p], \qquad
v_p = R_p\left(\sum_{a\ \mathrm{odd}} u_{p,a} + j\sum_{a\ \mathrm{even}} u_{p,a}\right).
$$

Packing the two polyphase branches into the real and imaginary parts allows a single 64-point complex DFT $V = \mathcal{F}_{64}(v) \in \mathbb{C}^{64}$ to transform both simultaneously. Even and odd QMF subbands are extracted in forward and reversed-conjugate order:

$$
Q_{2i}[t] = \frac{V_i}{64}, \qquad
Q_{2i+1}[t] = \frac{\overline{V_{63-i}}}{64}, \qquad 0 \le i < 32.
$$

### 3.3 Low-Band Hybrid Splitting and 77-Band Indexing

To improve low-frequency directional and room resolution, both filterbanks subdivide QMF bands $k = 0, 1, 2$ into 8, 4, and 4 hybrid subbands, respectively, while delaying the remaining 61 high bands ($k = 3, \ldots, 63$), yielding $8 + 4 + 4 + 61 = 77$ hybrid subbands. The table below maps each QMF band to its hybrid indices $h$ in the order used during Section 8 recombination (and Captured summation):

| QMF band $k$ | Nominal range (Hz) | Hybrid subbands $h$ |
|---|---|---|
| 0 | 0 to 375 | 0, 2, 4, 6, 7, 9, 3, 1 (conjugate $h = 3, 1$ on synthesis) |
| 1 | 375 to 750 | 12, 5, 8, 10 |
| 2 | 750 to 1125 | 13, 14, 15, 11 |
| 3 to 63 | $375k$ to $375(k+1)$ | $k + 13$ (16 to 76) |

**Public hybrid analysis.** The 16 low hybrid bands use a 13-tap real coefficient tensor $L_{k,i,\ell,h,r} \in \mathbb{R}$ of shape $3 \times 2 \times 13 \times 16 \times 2$. Writing $[z]_0 = \Re z$ and $[z]_1 = \Im z$, with $i, r \in \lbrace 0, 1 \rbrace$ selecting input and output components, each low band is a linear combination of 78 real input components:

$$
[X_h[t]]_r = \sum_{\ell=0}^{12}\sum_{k=0}^{2}\sum_{i=0}^{1}
L_{k,i,\ell,h,r} [Q_k[t - \ell]]_i, \qquad 0 \le h < 16.
$$

High bands take a 6-slot pure delay: $X_h[t] = Q_{h-13}[t - 6]$ ($16 \le h < 77$). Phase rotations and real/imaginary cross-coupling are embedded directly in $L$.

**Captured hybrid analysis.** Let $K_0 = 8$ and $K_1 = K_2 = 4$, with $U_{0,a}$ holding the first 11 entries of `kHybrid` and $U_{1,a} = U_{2,a}$ the last 11 entries ($0 \le a \le 10$). Folding taps congruent modulo $K_k$ into one bin before a $K_k$-point DFT is algebraically equivalent—by periodicity of the DFT kernel—to

$$
B_{k,i} = \sum_{a=0}^{10} Q_k[t - 10 + a] U_{k,a} e^{-j2\pi i(a-7)/K_k}, \qquad 0 \le i < K_k.
$$

Concatenating $B_0, B_1, B_2$ into a 16-element vector, permuting by $(0,7,1,6,2,9,3,4,10,5,11,15,8,12,13,14)$ to form $h = 0, \ldots, 15$, and conjugating $h = 1, 3$ produces the low hybrid bands; high bands take a 3-slot delay $X_h[t] = Q_{h-13}[t - 3]$ ($16 \le h < 77$). For example, $h = 5$ draws entry 9 of the concatenated list, namely $B_{1,1}$, which therefore recombines into $k = 1$. The resulting sequences $X_{c,h}[t] \in \mathbb{C}$ enter Section 7.

---

## 4. Transformation from Room Coordinates to Listener Frame

The block-start room coordinates $(X, Y, Z)$ from Section 2 are mapped into the listener frame and distance-parameter domain of the personalized model. The model stores four distance parameter sets; each filtered object path uses Near (index 1), Far (2), or Mid (3). Because each profile simultaneously configures axis scales, bounding limits, and distance constants, absolute physical distances in meters cannot be inferred from the profile name alone. Sections 4–6 operate per object and per control block, omitting indices $c, b$.

### 4.1 Re-Quantization and Axis Remapping

Because linear ramps in Section 2.2 may fall between original grid steps, the implementation re-quantizes coordinates before model evaluation. Let $\operatorname{clip}_{a,b}(v) = \min(b, \max(a, v))$ and let $q(v)$ round $32768v$ to nearest integer (halfway ties away from zero) and clamp from above at 32767:

$$
u = q\bigl(\operatorname{clip}_{0,1}((X + 1)/2)\bigr), \qquad
v = q\bigl(\operatorname{clip}_{0,1}((1 - Y)/2)\bigr), \qquad
w = q\bigl(\operatorname{clip}_{-1,1}(Z)\bigr).
$$

Forward, leftward, and upward listener-frame components $(f, l, z_0)$ are then recovered as

$$
f = 1 - \frac{2v}{32768}, \qquad
l = 1 - \frac{2u}{32768}, \qquad
z_0 = \frac{w}{32768}.
$$

Increasing rightward $X$ decreases leftward $l$; front center $(0, 1, 0)$ yields $(f, l, z_0) = (1, 0, 0)$. Note that Section 2.1 decodes metadata with denominator 32767 and ties-to-even, whereas this stage quantizes with denominator 32768 and ties-away-from-zero; both are fixed conventions of their respective stages.

### 4.2 Optional Directional Mapping, Axis Scaling, and Ray Clamping

If `header_integer_fields[0]` is zero or $f = l = 0$, set $\mathbf{m} = (f, l, z_0)$. Otherwise compute the sphericalized vector $\mathbf{m} \in \mathbb{R}^3$:

$$
a = \max(|f|, |l|), \qquad
H = \frac{f^2 + l^2}{a^2}, \qquad
V = 1 + \left(\frac{\min(|z_0|, a)}{\max(|z_0|, a)}\right)^2,
$$

$$
\mathbf{m} = \left(\frac{f}{\sqrt{HV}}, \frac{l}{\sqrt{HV}}, \frac{z_0}{\sqrt{V}}\right).
$$

Direct evaluation of the sum of squares confirms that dividing by $\sqrt{H}$ sets the horizontal norm to $a$ and dividing by $\sqrt{V}$ sets the 3D norm to $\max(a, |z_0|)$. For example, the horizontal corner $(1, 1, 0)$ maps to $(1/\sqrt{2}, 1/\sqrt{2}, 0)$, preventing room corners from artificially increasing radial distance.

Given the profile's axis scales $(a_0, a_1, a_2)$, the implementation forms $\mathbf{v} = (a_2 m_0, a_0 m_1, a_1 m_2)$ in internal axis order. For axis bounds $[L_i, U_i]$ ($i = 0, 1, 2$), the ray $\lambda\mathbf{v}$ is shortened to the first intersected boundary face while preserving direction:

$$
\lambda = \min\left(\lbrace 1 \rbrace \cup \lbrace L_i / v_i : v_i < L_i \rbrace \cup \lbrace U_i / v_i : v_i > U_i \rbrace\right).
$$

Define the clamped vector $\mathbf{r} = \lambda\mathbf{v} \in \mathbb{R}^3$, dimensionless radius $r = \lVert\mathbf{r}\rVert_2$, floored computation radius $r_\ast = \max(r, r_{\min})$, and center blend weight $\alpha = r / r_\ast \in [0, 1]$. The unit direction is $\mathbf{d} = (x, y, z) = \mathbf{r}/r$ for $r > 10^{-30}$ and $(1, 0, 0)$ near the origin. With model distance scale $D_m$ (in meters), physical radius is $r D_m$; the inverse-distance parameter $\eta$ (in $\mathrm{m}^{-1}$) is taken verbatim from `inverse_distance_per_m`.

For $r \ge r_{\min}$, $\alpha = 1$. Inside the minimum-radius region (e.g., $r = r_{\min}/4$), geometric path calculations continue to use $r_\ast = r_{\min}$ to avoid division by zero, while both directional response and interaural delay scale smoothly by $\alpha = 1/4$, eliminating discontinuities as a source approaches the origin.

---

## 5. Directional Basis, Interaural Delay, and Direct Frequency Response

### 5.1 36-Dimensional Spherical Polynomial Basis

For fixed ear and hybrid band, the mapping from direction to complex response is a function on the unit sphere $\mathbb{S}^2$, represented as a linear combination of 36 directional basis functions $\boldsymbol{\phi}(\mathbf{d}) \in \mathbb{R}^{36}$ with band-specific complex weights. Real spherical harmonics up to order 5 span $\sum_{\ell=0}^{5}(2\ell + 1) = 36$ degrees of freedom.

This dimension follows directly from spherical polynomials: substituting $z^2 = 1 - x^2 - y^2$ reduces any trivariate polynomial of total degree at most 5 on $\mathbb{S}^2$ to $p(x, y) + z q(x, y)$ with $\deg(p) \le 5$ ($1 + 2 + \cdots + 6 = 21$ monomials) and $\deg(q) \le 4$ ($1 + 2 + \cdots + 5 = 15$ monomials). Evaluating at $\pm z$ for any interior point $(x, y)$ of the unit disk and taking sums and differences uniquely recovers $p$ and $q$, proving linear independence of all $21 + 15 = 36$ terms. Since spherical harmonics are restrictions of homogeneous harmonic polynomials to $\mathbb{S}^2$, both bases span the same fifth-order space.

The model evaluates $\boldsymbol{\phi}(x, y, z) \in \mathbb{R}^{36}$ in the exact order below. Although several entries subtract lower-degree terms, their leading monomials remain distinct, ensuring an invertible change of basis from standard spherical harmonics; however, individual components are not orthonormal single-order spherical harmonics, so standard conventions (such as ACN/SN3D) cannot be substituted without altering directional responses:

$$
\begin{aligned}
\phi_0 &= 1,\\
(\phi_1, \ldots, \phi_3) &= (x, y, z),\\
(\phi_4, \ldots, \phi_8) &= (x^2 - 1/3,\ xy,\ xz,\ y^2 - 1/3,\ yz),\\
(\phi_9, \ldots, \phi_{12}) &= \bigl((x^2 - 3/5)x,\ (x^2 - 1/5)y,\ (x^2 - 1/5)z,\ (y^2 - 1/5)x\bigr),\\
(\phi_{13}, \ldots, \phi_{15}) &= \bigl(xyz,\ (y^2 - 3/5)y,\ (y^2 - 1/5)z\bigr),\\
(\phi_{16}, \ldots, \phi_{20}) &= (x^4 - 1/5,\ x^3y,\ x^3z,\ x^2y^2 - 1/15,\ x^2yz),\\
(\phi_{21}, \ldots, \phi_{24}) &= (xy^3,\ xy^2z,\ y^4 - 1/5,\ y^3z),
\end{aligned}
$$

$$
\begin{aligned}
(\phi_{25}, \phi_{26}, \phi_{27}) &= \bigl((x^4 - 3/7)x,\ (x^4 - 3/35)y,\ (x^4 - 3/35)z\bigr),\\
(\phi_{28}, \phi_{29}) &= \bigl((x^2y^2 - 3/35)x,\ x^3yz\bigr),\\
(\phi_{30}, \phi_{31}) &= \bigl((x^2y^2 - 3/35)y,\ (x^2y^2 - 1/35)z\bigr),\\
(\phi_{32}, \phi_{33}) &= \bigl((y^4 - 3/35)x,\ xy^3z\bigr),\\
(\phi_{34}, \phi_{35}) &= \bigl((y^4 - 3/7)y,\ (y^4 - 3/35)z\bigr).
\end{aligned}
$$

For example, front center $(1, 0, 0)$ gives $\phi_1 = 1$, $\phi_4 = 2/3$, and $\phi_7 = -1/3$; moving to the rear $(-1, 0, 0)$ flips the sign of every term with an odd power of $x$, allowing distinct front and back transfer functions.

### 5.2 Ear Look Vectors and Path-Length Correction

Five scalar parameters $m_0, \ldots, m_4$ are stored in `model_scalars`. Three separate ear-position evaluations share the same geometric formulation. For lateral offset parameter $a$ and correction parameter $c$, set $\epsilon = a\eta / r_\ast$. Because the left ear lies on the $+y$ (leftward) axis, the source's lateral coordinate shifts by $-\epsilon$ relative to the left ear and $+\epsilon$ relative to the right ear:

$$
\mathbf{v}_L = (x, y - \epsilon, z), \qquad
\mathbf{v}_R = (x, y + \epsilon, z), \qquad
\ell_e = \lVert\mathbf{v}_e\rVert_2, \qquad
\mathbf{d}_e = \frac{\mathbf{v}_e}{\ell_e}.
$$

Using the model's per-ear 36-element real correction vector $\mathbf{v}^{\mathrm{corr}}_e \in \mathbb{R}^{36}$, the corrected dimensionless acoustic path length is

$$
p_e(a, c) = r_\ast \ell_e + 2c\eta\thinspace\max\bigl(0, (\mathbf{v}^{\mathrm{corr}}_e)^\mathsf{T}\boldsymbol{\phi}(\mathbf{d}_e)\bigr).
$$

The first term is the 3D Euclidean distance and the second is a non-negative model-defined directional correction (vanishing when $c = 0$). Parameter selection by role is summarized below:

| Purpose | Offset $a$ | Correction $c$ | Output quantity |
|---|---|---|---|
| Interaural delay | $m_1$ | $m_2$ | Corrected paths $p_L^d, p_R^d$ |
| Direct interaural weights | $m_3$ | $m_4$ | Corrected paths $p_L^w, p_R^w$ |
| Directional response evaluation | $m_0$ | 0 | Unit look vectors $\mathbf{d}_e^H$ (directly $\mathbf{d}$ if $m_0 = 0$) |

These three parameter pairs are independent model entries and should not be interpreted as a single physical head radius; their original fitting criteria are unconfirmed.

### 5.3 Path-Length Difference and Grouped Phase Stepping

Converting the path-length difference to meters ($|p_R^d - p_L^d| D_m$), dividing by the implementation's speed of sound $343.3\thinspace\mathrm{m/s}$, and scaling by $F_s$ and center weight $\alpha$ gives the fractional interaural delay in samples:

$$
\Delta = |p_R^d - p_L^d| D_m \frac{F_s}{343.3} \alpha.
$$

Delay phase is applied only to the farther ear (neither ear when $p_L^d = p_R^d$). For example, at $\alpha = 1$, a $0.17165\thinspace\mathrm{m}$ path difference corresponds to $0.5\thinspace\mathrm{ms}$, or $\Delta = 24$ samples.

By Section 1.2, equally spaced frequencies share a constant phase ratio under pure delay. The model exploits this via grouped phase stepping: initialize cumulative phase $P = 1$ and step factor $U = 1$, then iterate $h = 0, \ldots, 19$ over `hybrid_flags`:

| `hybrid_flags[h]` | Update rule |
|---|---|
| 1 | Consume the next `hybrid_values` entry $\omega_g$, set $U = e^{j\omega_g \Delta}$, then update $P \leftarrow PU$ |
| 2 | Keep $P$ and $U$ unchanged |
| Other | Keep $U$ unchanged, update $P \leftarrow PU$ |

Each updated $P$ becomes $P_{e,h}$ for the farther ear; the nearer ear and all bands $h \ge 20$ use $P_{e,h} = 1$. Sign conventions are encoded directly in `hybrid_values` and must not be negated. For instance, flags $1, 0, 2$ with initial step $e^{j\theta}$ produce $e^{j\theta}, e^{2j\theta}, e^{2j\theta}$. This step captures relative interaural phase without modeling overall source-to-head propagation time.

### 5.4 Directional Field Evaluation and Interaural Cross-Weights

Each ear's directional field forms a complex matrix $\mathbf{C}_e \in \mathbb{C}^{77 \times 36}$ whose rows correspond to hybrid subbands and whose columns match the 36 basis functions of Section 5.1. During model unpacking, plain Q15 integers divide by 32768 (entries with exponent $E$ additionally scale by $2^E$) into `float32` four-band-interleaved arrays $F_e$. Indexing real/imaginary components by $r \in \lbrace 0, 1 \rbrace$,

$$
[C_{e,h,i}]_r = F_e\bigl[(h \bmod 4) + 4(2i + r + 72\lfloor h / 4 \rfloor)\bigr].
$$

Each group stores $36 \times 2 = 72$ four-band tuples, with only valid lanes read in the final group. Evaluating $\boldsymbol{\phi}(\mathbf{d}_e^H)$ once per ear and control block yields the phase-shifted directional response across all 77 bands:

$$
H_{e,h} = P_{e,h} \sum_{i=0}^{35} C_{e,h,i} \phi_i(\mathbf{d}_e^H).
$$

Two additional $36 \times 36$ matrices parsed from the model file are not multiplied again here; $\mathbf{C}_e$ is evaluated directly.

The two ears of one source can share projection products only when the final field offset is zero and each column has a fixed $\sigma_i\in\lbrace-1,+1\rbrace$ satisfying $C_{R,h,i}=\sigma_i C_{L,h,i}$ in all 77 bands. The implementation checks all $77\times36\times2$ pairs of finite real values, including imaginary components, for exact agreement at load time. If any check fails it evaluates both projections independently. Both paths retain column order and evaluate path corrections, phases and ear weights separately.

Under an inverse-distance pressure approximation, left-to-right amplitude scales as $1/p_L^w : 1/p_R^w = p_R^w : p_L^w$. Normalizing to unit $\ell_2$ norm gives the cross-weights

$$
W = \sqrt{(p_L^w)^2 + (p_R^w)^2}, \qquad
w_L = \frac{p_R^w}{W}, \qquad
w_R = \frac{p_L^w}{W}.
$$

For example, $(p_L^w, p_R^w) = (3, 4)$ gives $(w_L, w_R) = (0.8, 0.6)$, weighting the closer left ear higher. Unit normalization applies only to this factor; combining directional field gains and room reflections can still produce output peaks above unity.

---

## 6. Direct Gains, Center Blending, and Room Send

Let $a_0', a_1'$ denote the two values in `header_float_scalars`, and define effective radius $\rho = r a_0' D_m$. The common direct-sound distance multiplier $g$ and room send $s$ are

$$
(g, s) =
\begin{cases}
(1, 0), & \text{Near},\\
\left(\dfrac{1}{\sqrt{1 + a_1' \rho^2}},\ \dfrac{\rho}{\sqrt{1 + a_1' \rho^2}}\right), & \text{Mid or Far}.
\end{cases}
$$

For Mid and Far, $s/g = \rho$ and $g^2 + a_1' s^2 = 1$, so the room-to-direct ratio grows monotonically with $\rho$. Near zeroes the room send while retaining directional filtering and interaural cues.

Effective interaural weights $\widetilde{w}_e$ and the center reference coefficient $\beta$ depend on whether default ear-weight parameters are active:

$$
(\widetilde{w}_L, \widetilde{w}_R, \beta) =
\begin{cases}
(w_L, w_L, 0.9998489618301392\thinspace w_L), & m_3 = m_4 = 0,\\
(w_L, w_R, 0.7070000171661377), & \text{otherwise}.
\end{cases}
$$

In the first branch both ears have equal path lengths ($w_L = w_R$). The center reference uses only the constant column $C_{e,h,0}$ without interaural phase $P_{e,h}$. Linearly blending directional and center terms by $\alpha$ produces the control-block direct complex gain and room send:

$$
G_{c,e,h}[b] = g\bigl(\alpha \widetilde{w}_e H_{e,h} + (1 - \alpha)\beta C_{e,h,0}\bigr), \qquad
s_c[b] = s.
$$

At $r = 0$ ($\alpha = 0$) only the center reference remains; for $r \ge r_{\min}$ ($\alpha = 1$) the center term vanishes. The constants `0.9998489618301392` and `0.7070000171661377` come directly from the existing implementation and cannot be derived solely from the normalization formulas above.

**LFE path.** Plane $c = 0$ sets $s_0[b] = 0$ and applies identical real gains to both ears: the 16 low hybrid bands ($0 \le h < 16$) use the 16 IEEE 754 `float32` bit patterns in [`kSpecialLfeLowBits`](../src/rosella_renderer.cpp), and bands $16 \le h < 77$ are zero. Because those 16 coefficients vary in both sign and magnitude, they cannot be replaced by an ideal brickwall low-pass filter.

---

## 7. Direct Summation and Room Reverberation Convolution

### 7.1 Subband Direct Sum and Shared Room Input

Let $J$ count the full-band distance paths after routing in Section 2.3. Each object retains a primary path and adds other distance paths as needed. In this sum $c=1,\ldots,J$ indexes those paths and $c=0$ remains LFE. With one distance per object, $J=M$.

For timeslot $t$, its control block is $b = \lfloor t / 8 \rfloor$. Combining the subband signals $X_{c,h}[t]$ from Section 3 with $G_{c,e,h}[b]$ and $s_c[b]$ from Section 6 yields the direct ear signals $D_{e,h}[t]$ and shared room excitation $U_h[t]$:

$$
D_{e,h}[t] = \sum_{c=0}^{J} G_{c,e,h}[b] X_{c,h}[t], \qquad
U_h[t] = \sum_{c=0}^{J} s_c[b] X_{c,h}[t].
$$

Although summation order is invariant in exact arithmetic, floating-point rounding depends on order; the implementation accumulates in reverse order $c = J, J-1, \ldots, 0$. Because all sources excite one linear time-invariant room, summing weighted sends into a single $U_h[t]$ prior to convolution is exact. Source movement affects only newly injected energy; previously injected room energy continues to decay along the room impulse response.

Analysis proceeds in groups of 16 slots with independent histories for every object and distance profile. Gains still update every eight slots. Only the first 64 send bands feed the room, which continues to convolve with the complete impulse response.

### 7.2 Room Impulse Response Generation from Table A

The room model inside `.personalized_headphone` is specified in Table A as a discrete recursive network running at the 750 Hz **timeslot** rate $t$. During initialization, the renderer drives the network with an impulse and truncates the resulting impulse response $h_{e,h}[\ell]$ for subsequent fast convolution. Only the first 64 hybrid bands ($h = 0, \ldots, 63$; $h = 63$ maps to QMF band $k = 50$ per Section 3.3) produce room output; bands $64 \le h < 77$ have zero room contribution.

Fix a single band and omit $h$. Let $\delta[0] = 1$ (zero for $t \ne 0$) and drive the network with $u[t] = 0.70710677\thinspace\delta[t]$, with all delay lines initialized to zero and identical linear operators acting on real and imaginary parts.

**1. Three cascaded all-pass stages.** Each stage reads real gain $a$ and integer slot delay $d$ from Table A and updates delay state $v[t]$:

$$
v[t] = u[t] - a v[t - d], \qquad
y[t] = a v[t] + v[t - d],
$$

passing $y[t]$ to the next stage. For input $e^{j\Omega t}$, delaying by $d$ slots multiplies by $z_d = e^{-j\Omega d}$, giving transfer function $(a + z_d)/(1 + a z_d)$. For real $a$, numerator and denominator share squared modulus $1 + a^2 + 2a\cos(\Omega d)$, so steady-state magnitude is identically unity while phase dispersion spreads impulse energy in time.

**2. Four-line feedback delay network (FDN).** Denote the all-pass output by $u'[t]$ and the complex sequences written into the four delay lines by $m_i[t]$ ($i = 0, 1, 2, 3$), with delays $d_i$ from `table_a_four_integers`. The real $4 \times 4$ mixing matrix $\mathbf{A}_ {\mathrm{FDN}} \in \mathbb{R}^{4 \times 4}$ is stored column-major in `table_a_vector16` ($[\mathbf{A}_ {\mathrm{FDN}}]_ {i,j}$ at entry $i + 4j$). With per-band complex feedback coefficients $f_i \in \mathbb{C}$,

$$
b_i[t] = u'[t] + \sum_{j=0}^{3} [\mathbf{A}_{\mathrm{FDN}}]_{i,j} m_j[t - d_j], \qquad
m_i[t] = f_i b_i[t].
$$

Each timeslot reads prior delay-line contents before writing the new state, allowing energy to recirculate across unequal loop delays after the excitation ends.

**3. Multi-tap stereo output.** The main tap reads prior to writing at common delay $d_{\mathrm{tap}}$ (`table_a_integer`) with real weights $a_i'$; additional tap groups $r$ read after writing at delays $d_r'$ through real matrices $\mathbf{A}^{(r)} \in \mathbb{R}^{4 \times 4}$ and complex scalars $c_r \in \mathbb{C}$. Per-ear complex output weights $B_{e,i} \in \mathbb{C}$ form the band's room impulse response:

$$
v_i'[t] = a_i' m_i[t - d_{\mathrm{tap}}] + \sum_r c_r \sum_{j=0}^{3} A^{(r)}_{i,j} m_j[t - d_r'], \qquad
h_e[t] = \sum_{i=0}^{3} B_{e,i} v_i'[t].
$$

Parameters $f_i, a_i', B_{e,i}$ come from the 8-, 4-, and 16-row coefficient tables of Table A (complex values stored as real/imaginary row pairs). Because additional taps read after writing, $d_r' = 0$ accesses the newly computed $m_j[t]$; ring buffers use the maximum feedback delay as length. All 64 bands are uncoupled and run in parallel. Truncating to the first $L = 4096$ slots yields finite impulse responses $h_{e,h}[\ell]$ ($0 \le \ell < L$) spanning $4096 / 750 \approx 5.461\thinspace\mathrm{s}$; this truncation length is an engineering choice.

### 7.3 FFT Block Convolution and Overlap-Add

By linearity, the room return $R_{e,h}[t]$ and combined hybrid subband signal $Y_{e,h}[t]$ are

$$
R_{e,h}[t] = \sum_{\ell=0}^{L-1} h_{e,h}[\ell] U_h[t - \ell], \qquad
Y_{e,h}[t] = D_{e,h}[t] + R_{e,h}[t].
$$

For example, a single-slot send impulse of amplitude 0.3 at slot 2 contributes $0.3 h_{e,h}[5]$ at slot 7, illustrating how the slot time base governs reverberation decay.

Convolving a batch of $K$ slots with an $L$-slot response produces non-zero terms up to index $(K - 1) + (L - 1)$, requiring length $K + L - 1$. Choosing the smallest power of two $F \ge K + L - 1$ and zero-padding both sequences to length $F$ prevents circular wrap-around. Substituting $t = m + \ell$ into the $F$-point DFT factors the convolution into pointwise multiplication:

$$
\mathcal{F}_F(R)_k =
\left(\sum_{m=0}^{K-1} U[m] e^{-j2\pi km / F}\right)
\left(\sum_{\ell=0}^{L-1} h[\ell] e^{-j2\pi k\ell / F}\right).
$$

After inverse DFT, the $L - 1$ overlap samples saved from the previous batch are added to the start of the result, the first $K$ slots are emitted, and the trailing $L - 1$ slots are retained (overlap-add). For a full batch $K = 1536$, $K + L - 1 = 5631$, so $F = 8192$. Note that this FFT operates along the **time axis of a single hybrid subband**, distinct from the sample-axis filterbank FFTs of Section 3.

Both ears use the same room input spectrum for a given hybrid band. The implementation holds one band of input at a time and multiplies it by the spectrum of each ear's full $L$-tap response. It stores $L-1$ contiguous overlap values per ear and band. When $K<L-1$, unconsumed overlap contributes to the history retained for the next batch.

---

## 8. Synthesis from 77 Hybrid Bands to Stereo PCM

Synthesis executes independently per ear (omitting $e$). First, both filterbanks recombine the 77 hybrid subbands $Y_h[t]$ into 64 QMF subbands $\widehat{Q}_k[t]$ according to Section 3.3:

$$
\begin{aligned}
\widehat{Q}_0 &= Y_0 + Y_2 + Y_4 + Y_6 + Y_7 + Y_9 + \overline{Y_3} + \overline{Y_1},\\
\widehat{Q}_1 &= Y_{12} + Y_5 + Y_8 + Y_{10},\\
\widehat{Q}_2 &= Y_{13} + Y_{14} + Y_{15} + Y_{11},\\
\widehat{Q}_k &= Y_{k+13}, \qquad 3 \le k < 64.
\end{aligned}
$$

Public performs this recombination via a 154-entry sparse real/imaginary table (conjugation corresponding to weight $-1$ on the imaginary part), while Captured sums explicitly as written above; both are identical in exact arithmetic and differ only in floating-point summation order.

**Public synthesis.** Unpack the 64 complex subbands into a real column vector $\mathbf{q}_ t \in \mathbb{R}^{128}$ with $q_t[2k] = \Re\widehat{Q}_ k[t]$ and $q_t[2k+1] = \Im\widehat{Q}_ k[t]$. For each intra-slot sample $p \in \lbrace 0, \ldots, 63 \rbrace$, project onto four basis vectors $B_{p,r,i} \in \mathbb{R}$ (`qmf_basis`) and filter across 10 timeslots with $A'_{p,\ell,r} \in \mathbb{R}$ (`qmf_taps`):

$$
v_{t,p,r} = \sum_{i=0}^{127} B_{p,r,i} q_t[i], \qquad
y^{\mathrm{raw}}[64t + p] = \sum_{\ell=0}^{9}\sum_{r=0}^{3} A'_{p,\ell,r} v_{t-\ell,p,r}.
$$

**Independent reconstruction of the Public coefficients.** The [embedded tables](../src/public_filterbank_tables.cpp) preserve the bytes of all six coefficient arrays in the Python v1 archive. The archive comes from early measurements of the `spatialaudio.dll` filterbank responses. See the [source notes](../../../THIRD_PARTY_NOTICES.md#rosella-public-滤波器组).

For independent reconstruction, use the public SBR window $c$ with its signs restored to set $a_{p,\ell}=(-1)^\ell c_{63-p+64\ell}/128$ in the analysis matrix of Section 3.1. Interleave real and imaginary parts of the 64 columns at lag $s$ to form $F_s\in\mathbb{R}^{128\times64}$, zero outside $s=0,\ldots,9$. Let $u,p$ denote the input and output phases and $d=0,\ldots,18$ the cascade lag. Stack the analysis responses in $M$ and represent the target 577-sample delay by $P$. The 10-tap synthesis kernel follows from the scaled adjoint.

$$
M_{64d+u,128\ell+i}=(F_{d-\ell})_{i,u},\qquad
P_{64d+u,p}=\mathbf{1}_{64d+p=u+577},\qquad
X_0=256 M^\top P.
$$

The cascade satisfies $M X_0\approx P$. Before rounding the synthesis kernel, the maximum absolute entrywise deviation is about `6.95e-4`. The six hybrid slots bring the peak delay to $577+6\times64=961$ samples. Round $X_0$ to `float32` and reshape each column into a $10\times128$ matrix. A rank-4 truncated SVD in `float64` gives factors of size $10\times4$ and $4\times128$.

Run [`python tools/generate_rosella_kernels.py --public --fetch --check`](https://github.com/TheM14/Dekophony/blob/python-reference/tools/generate_rosella_kernels.py) at the root of `python-reference`. The version field and three hybrid arrays match v1 byte for byte. The maximum absolute errors are about `4.66e-10` for the QMF analysis coefficients and `2.39e-7` for the synthesis matrix `taps @ basis`. Singular vectors can change sign, so individual factors need not match byte for byte.

**Captured synthesis.** Form $v \in \mathbb{C}^{64}$ with $v_i = \overline{\widehat{Q}_ {2i}}$ and $v_{32+i} = \widehat{Q}_ {63-2i}$ ($0 \le i < 32$), then compute $Z_{t,p} = R_p \mathcal{F}_ {64}(v)_ p$ (the forward FFT suffices because reordering and conjugation invert the exponent sign). Alternating real and imaginary parts by lag parity and filtering with the reversed prototype $P_{63-p, 9-\ell}$ gives

$$
y^{\mathrm{raw}}[64t + p] = 2 \sum_{\ell=0}^{9} \sigma_\ell P_{63-p, 9-\ell} [Z_{t-\ell,p}]_{\ell \bmod 2}.
$$

The factor 2 cancels the analysis factor $1/2$, while the analysis factor $1/64$ matches the 64-point DFT scaling. Public and Captured maintain separate analysis, hybrid, and synthesis histories and cannot be mixed.

---

## 9. Startup Latency, Flushing, and Output Length

Passing a unit impulse directly through the complete analysis–hybrid–synthesis chain measures the end-to-end filterbank latency $d_f$: **961 samples** for Public and **448 samples** for Captured. This empirical calibration accounts for multi-stage filtering, hybrid splitting, and phase alignment. The renderer discards the first $d_f$ stereo sample pairs from the programme ($y_e[n] = y_e^{\mathrm{raw}}[n + d_f]$), shifting both ears identically so ITDs remain intact. This latency compensation is separate from the 2.048 s full-batch buffering delay.

For total input length $N_{\mathrm{in}} > 0$ samples per channel and configured tail duration $T \ge 0$ seconds, `finish` first zero-pads any trailing partial control block by $p = \bigl(512 - (N_{\mathrm{in}} \bmod 512)\bigr) \bmod 512$ samples to a multiple of 512, then feeds silence of length

$$
N_{\mathrm{flush}} = 512\left\lceil\frac{48000 T + d_f + 512}{512}\right\rceil,
$$

covering the requested tail, filterbank latency $d_f$, and one 512-sample guard block. Synthesis produces $N_{\mathrm{in}} + p + N_{\mathrm{flush}}$ samples per ear; stripping the leading $d_f$ samples and trailing internal pad $p$ yields the total per-ear output delivered across all `render` and `finish` calls:

$$
N_{\mathrm{out}} = N_{\mathrm{in}} + N_{\mathrm{flush}} - d_f.
$$

An empty programme ($N_{\mathrm{in}} = 0$) returns empty output. Even when $T = 0$, the guard block and 512-sample rounding still emit a short drained tail. The C streaming adapter enforces separate tail-frame padding rules; see [Buffering and host integration](../README.en.md#buffering-and-host-integration).

The longest Public polyphase lag is nine slots. Low hybrid bands add at most 12 slots and high bands add six. During the final flush, a group starting at $64t\ge N_{\mathrm{in}}+21\times64$ has identically zero analysis and direct signals. Metadata updates, room tails, synthesis, dry delay and output delivery continue on the original schedule.

### 9.1 Worked Length Examples and File-Task Trimming

- **Non-block-aligned short input.** For $N_{\mathrm{in}} = 1601$ and $T = 0.02\thinspace\mathrm{s}$, internal padding is $p = 447$. Public flushes $N_{\mathrm{flush}} = 2560$ and delivers $1601 + 2560 - 961 = 3200$ samples per ear; Captured flushes $N_{\mathrm{flush}} = 2048$ and delivers $1601 + 2048 - 448 = 3201$ samples per ear. Neither truncates the final 65 samples of the partial control block.
- **20-frame JOC input.** For $N_{\mathrm{in}} = 20 \times 1536 = 30720$, Public filterbank, and $T = 0.1\thinspace\mathrm{s}$, $N_{\mathrm{flush}} = 6656$ and the component outputs $30720 + 6656 - 961 = 36415$ samples per ear.

Outside the standalone component, the [file task](../../../core/task/task.cpp) optionally trims trailing near-silence during draining. Let $N_r$ denote the per-ear samples already emitted by `render` prior to `finish`. After converting output to `float32`, let $L$ be one plus the index of the last sample satisfying $\max(|y_L[n]|, |y_R[n]|) > \varepsilon$ ($L = 0$ if never exceeded). The WAV length written is

$$
N_{\mathrm{WAV}} = \min\bigl(N_{\mathrm{out}}, \max(N_r, L)\bigr),
$$

with default threshold $\varepsilon = 10^{-8}$. For the 20-frame sub-batch example above, $N_r = 0$, so $L$ determines the WAV length. Direct C++ component and C stream callers do not apply this trim.

---

## 10. Verification and Scope Boundaries

- **Filterbank verification.** [Filterbank tests](../tests/test_rosella_filterbank.cpp) check chunk invariance and the impulse peak delay before and after reset for both banks (961 samples for Public and 448 for Captured). For Captured, the tests also compare QMF analysis, hybrid splitting, recombination, and QMF synthesis against [independent reference vectors](../tests/rosella_filterbank_vectors.h) and check channel isolation.
- **Public analysis.** Two independent 128-point FFT branches provide reference complex values for all 64 bands across three channels and a split input.
- **Public synthesis.** The tests compare the low-band recombination against the general sparse map and the synthesis output against scalar dot products in tap order. The input covers one eight-row block and three remaining rows.
- **Directional projection.** The tests compare [shared products](../src/direction_projection.h) with independent dot products for both ears. Rejection cases cover a nonzero offset, one inconsistent imaginary sign, a one-ULP difference, an incomplete field and nonfinite coefficients.
- **Renderer end-to-end verification.** When supplied a `.personalized_headphone` file, [public API tests](../tests/test_rosella_binaural.cpp) inject an impulse of amplitude 0.25 on the last of 19 objects for each filterbank and compare single-call 1601-sample submission against split 111 + 1490-sample submission, along with standalone LFE rendering, draining, and reset checks.
- **Streaming and source isolation.** Two sources at different positions carry opposite signals. The test checks that the output survives cancellation and compares every sample from a single submission with split submissions across 64-, 512- and 98,304-sample boundaries.
- **Implementation sources and limitations.** The [Public tables](../src/public_filterbank_tables.cpp) and [Captured tables](../src/captured_filterbank_tables.h) ship with the library, implemented in [`PublicFilterbank`](../src/public_filterbank.cpp) and [`CapturedFilterbank`](../src/captured_filterbank.cpp). [Model parsing](../src/rosella_model.cpp) and [directional/room processing](../src/rosella_renderer.cpp) depend on caller-supplied listener data; changing the model file alters both directional responses and reverberation. These tests verify numerical consistency and scheduling rules and make no universal perceptual claim about any particular HRTF dataset across listeners.
