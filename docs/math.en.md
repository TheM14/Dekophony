# From decoded samples to object audio and playback

[中文](math.md) · [Project home](../README.en.md) · [Object frame](object-audio.md) · [Components](../module/README.md)

A footstep crossing a screen has a waveform and a trajectory. Reconstruction estimates the waveform from a multichannel mix. The scene associates it with positions over time. A speaker renderer distributes that sound across loudspeakers, a binaural renderer estimates the signals reaching the ears, and a master exporter preserves separate tracks and metadata for later rendering.

This guide follows the clocks, coordinates and levels across those boundaries. The component guides contain the detailed equations.

## 1. Two ways to produce a frame

The sample rate is $F_s=48000$ Hz. All sample counts are per channel. Absolute sample $n$ occurs at $n/F_s$ seconds. A frame starting at $P$ with length $N$ covers $[P,P+N)$. The next frame starts at $P+N$ regardless of the channel count.

### E-AC-3 JOC

The [decoder](../module/eac3_decoder/docs/eac3-decoder.md) delivers interleaved PCM. The same elementary stream supplies ID14 matrix parameters and ID11 scene metadata through [EMDF](../module/emdf/README.md) and [OAMD](../module/oamd/README.md). Independent and dependent substreams can describe the same time interval. The supported processing unit spans six blocks of 256 samples, or 32 ms. Other E-AC-3 syncframe lengths exist.

For frame $f$, slot $t=0,\ldots,23$ and sample within that slot $r=0,\ldots,63$,

$$
n=1536f+64t+r,\qquad N=6\times256=24\times64.
$$

In a normal frame the input gain `clipgain` acts before delay or filtering. A multiband analysis filter bank advances by 64 samples with a 640-sample window. Its 64 overlapping bands span the positive frequency range up to 24 kHz. Band $b$ is centered at $(b+1/2)375$ Hz. The **375 Hz spacing** and the **750 complex values per second** in each band describe different axes. At the 375 Hz boundary the first two filters both have a normalized magnitude of about 0.70749.

Each carrier supplies a $64\times24$ complex array. After alignment and the optional surround phase correction, take the $C=5$ or $7$ carriers at one band and global slot $s=24f+t$ as a column $\widehat{\mathbf x}_{b,s}$. Expanding the parameter bands and interpolating the targets gives the real matrix $\mathbf M_{b,s}$. Each row specifies one combination of the carriers,

$$
\underbrace{\mathbf z_{b,s}}_{15\times1}
=\underbrace{\mathbf M_{b,s}}_{15\times C}
 \underbrace{\widehat{\mathbf x}_{b,s}}_{C\times1}.
$$

Synthesis converts the subbands back into one real waveform per object. LFE follows a separate delay. Normal output samples are clamped, scaled by the user gain and stored as float32. The ID11 object gain remains in the scene.

See the [English reconstruction equations](../module/joc_rebuilder/docs/joc-rebuilder-math.en.md) for differential decoding, expansion, interpolation, analysis and synthesis. The [full derivation in Chinese](../module/joc_rebuilder/docs/joc-rebuilder-math.md) includes all eight parameter-band mappings, the [filter responses](../module/joc_rebuilder/docs/figures/joc-qmf-response.svg), the low-band FIR coefficients, recovery states and impulse experiments.

### Multichannel programme PCM

A finished 5.1 programme in FL, FR, FC, LFE, BL, BR order already contains six discrete signals. The [PCM source](../module/multichannel_pcm/docs/multichannel-pcm-math.md) moves LFE to plane 0 and preserves the other channels in order. For example, at unity gain,

$$
(0.1,0.2,0.3,0.4,0.5,0.6)^{\mathsf T}
\longmapsto
(0.4,0.1,0.2,0.3,0.5,0.6)^{\mathsf T}.
$$

Plane 4 still carries BL. Its position is known at sample 0. The first frame supplies all positions and later frames inherit them. No JOC delay enters this path. A short final frame uses its actual sample count as the plane stride.

## 2. A shared boundary

The [frame definition](../include/dekophony/object_audio.h) reserves plane 0 for LFE even when it is silent. With $M$ full-band slots the frame holds $(M+1)N$ float32 samples. Skip LFE and LFE2 declarations and keep the remaining declarations in order, including inactive ones. Entry $o$ of that zero-based list maps to plane $o+1$ where both exist. A missing scene means no new update.

### Coordinates

In a centered coordinate system, positive $x,y,z$ mean right, forward and up. Room coordinates increase to the right and towards the rear,

$$
u=(x+1)/2,\qquad v=(1-y)/2,\qquad w=z.
$$

The frame stores Q15 integers with unit step $1/32768$ and positive saturation at 32767. For example, front center $(0,1,0)$ becomes $(16384,0,0)$. For ADM, DAMF and Rosella dynamic positions the shared [conversion](../core/foundation/geometry.h) maps the positive endpoint to unity. Define $R_m(q)=\operatorname{round}(mq/32767)/m$ on valid inputs. Then

$$
(x,y,z)=\bigl(2R_{62}(q_x)-1,\ 1-2R_{62}(q_y),\ R_{15}(q_z^\ast)\bigr).
$$

Disabled elevation gives $q_z^\ast=0$. With elevation enabled, DAMF preserves signed height, while ADM and Rosella use $\max(0,q_z)$. The speaker renderer begins with the Q15 room coordinates. Object amplitude uses Q12, so `gain_q` equal to 4096 means unity.

### Reference delay and event time

In the unit-gain reference path all 64 sample positions within a slot give a filter-bank impulse peak at 577 samples. Ten slots of alignment give $D_{\rm PCM}=577+640=1217$ samples from decoded PCM. In a raw-stream experiment the front-left impulse at 1664 appeared in decoded PCM at 1920 and in the object at 3137. The extra 256 samples explain the default $256+1217=1473$ samples of event compensation for this time origin. Check the origin separately if a source has already trimmed its initial padding. Frame timestamps remain unchanged.

Let $W$ be the outer offset, $E$ the element offset, $U$ the stored block offset including $E$, and $D$ the compensation, all in samples. The raw event time is $P+W+U$. The nearest 32-sample boundary, with ties going to the earlier one, is

$$
A(t)=32\left\lfloor (t+15)/32\right\rfloor.
$$

For subsequent updates Rosella and DAMF schedule each block at $A(P+W+U+D)$. ADM uses only the first block of each update. The Dolby equal-power implementation preserves the legacy schedule $A(P+D_s+E+U)$ with a separately configurable speaker offset $D_s$. This counts the element offset twice and omits the outer offset. With $P=1536,W=20,E=U=4,D_s=D=1473$ the first rule gives 3040 and the speaker rule gives 3008. The difference is in event timing. Keep the original fields intact.

## 3. Three outputs

**Loudspeakers.** At relative position $\lambda$ between adjacent speakers the amplitude weights $\cos(\pi\lambda/2)$ and $\sin(\pi\lambda/2)$ have unit squared sum. This property applies to point panning. Calibration, surround downmix and addition of correlated objects can change the final level. The [speaker equations](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.en.md) cover all four warp modes and the 32-sample gain ramps. The [full guide](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md) derives the size, Bed and ISF paths.

**Headphones.** Rosella analyzes object PCM using its own 64-band filter bank and 77 hybrid bands. It samples the position every 512 samples. A ramp starting at 3008 and lasting 256 samples has advanced by $(3072-3008)/256=1/4$ at the next query. The renderer evaluates directional filters and interaural differences, combines direct sound with the model's room response and synthesizes stereo. It compensates its own 961- or 448-sample filter delay. See the [bank comparison](../module/rosella_binaural_renderer/docs/rosella_filterbank.en.md) and [Rosella derivation](../module/rosella_binaural_renderer/docs/rosella-binaural-math.md).

**Master files.** The [exporter](../module/atmos_master_exporter/docs/object-export.md) takes 15 full-band slots plus LFE. A Bed of $B$ channels gives $B+15$ tracks. Only the LFE Bed channel carries audio. Full-band slot $o$ occupies physical track $B+1+o$, counting tracks from 1. If the programme sample peak $P_{\rm peak}$ exceeds 1, all channels receive the same factor $10^{-0.1/20}/P_{\rm peak}$ before 24-bit quantization. Lower peaks retain their original level. Object gain stays in the metadata.
