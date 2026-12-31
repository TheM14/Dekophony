# Object audio frames, coordinates and timing

[完整中文说明](object-audio.md) · [C++ frame](../include/dekophony/object_audio.h) · [Object audio C ABI (Chinese)](object-audio-abi.md) · [Signal chain](../README.en.md#modules-and-data-flow)

## Samples and planes

The sample rate is $F_s=48000$ Hz. All sample counts are per channel. Absolute sample $n$ occurs at $n/F_s$ seconds. A frame starting at $P$ with length $N$ covers $[P,P+N)$. The next frame starts at $P+N$ regardless of the channel count.

The [frame definition](../include/dekophony/object_audio.h) reserves plane 0 for LFE even when it is silent. With $M$ full-band slots the frame holds $(M+1)N$ float32 samples. Skip LFE and LFE2 declarations and keep the remaining declarations in order, including inactive ones. Entry $o$ of that zero-based list maps to plane $o+1$ where both exist. A missing scene means no new update.

The [JOC Rebuilder](../module/joc_rebuilder/docs/joc-rebuilder-math.en.md) supplies 15 full-band slots and 1536 samples per plane. With a single mode per object and $B$ bed channels the [master exporter](../module/atmos_master_exporter/docs/object-export.en.md#1-bed-layouts-and-track-assignment) puts slot $o$ on physical track $B+1+o$, counting tracks from 1. The exporter fixes $M$ at the first accepted frame and writes one track per distinct mode of each object, up to 118 object tracks per master. The bed layout does not change the frame.

### Multichannel programme PCM

A finished 5.1 programme in FL, FR, FC, LFE, BL, BR order already contains six discrete signals. The [PCM source](../module/multichannel_pcm/docs/multichannel-pcm-math.en.md) moves LFE to plane 0 and preserves the other channels in order. For example, at unity gain,

$$
(0.1,0.2,0.3,0.4,0.5,0.6)^{\mathsf T}
\longmapsto
(0.4,0.1,0.2,0.3,0.5,0.6)^{\mathsf T}.
$$

Plane 4 still carries BL. Its position is known at sample 0. The first frame supplies all positions and later frames inherit them. No JOC delay enters this path. A short final frame uses its actual sample count as the plane stride.

## Coordinates

In a centered coordinate system, positive $x,y,z$ mean right, forward and up. Room coordinates increase to the right and towards the rear,

$$
u=(x+1)/2,\qquad v=(1-y)/2,\qquad w=z.
$$

The frame stores Q15 integers with unit step $1/32768$ and positive saturation at 32767. For example, front center $(0,1,0)$ becomes $(16384,0,0)$. For ADM, DAMF and Rosella dynamic positions the shared [conversion](../core/foundation/geometry.h) maps the positive endpoint to unity. Define $R_m(q)=\operatorname{round}(mq/32767)/m$ on valid inputs. Then

$$
(x,y,z)=\bigl(2R_{62}(q_x)-1,\ 1-2R_{62}(q_y),\ R_{15}(q_z^\ast)\bigr).
$$

Disabled elevation gives $q_z^\ast=0$. With elevation enabled, DAMF preserves signed height, while ADM and Rosella use $\max(0,q_z)$. The speaker renderer begins with the Q15 room coordinates. Object amplitude uses Q12, so `gain_q` equal to 4096 means unity.

## Reference delay and event time

In the [unit-gain JOC reference path](../module/joc_rebuilder/docs/joc-rebuilder-math.en.md) all 64 sample positions within a slot give a filter-bank impulse peak at 577 samples. Ten slots of alignment give $D_{\mathrm{PCM}} = 577 + 640 = 1217$ samples from decoded PCM. In a raw-stream experiment the front-left impulse at 1664 appeared in decoded PCM at 1920 and in the object at 3137. The extra 256 samples explain the default $256 + 1217 = 1473$ samples of event compensation for this time origin. Check the origin separately if a source has already trimmed its initial padding. Frame timestamps remain unchanged.

Let $W$ be the outer offset, $E$ the element offset, $U$ the stored block offset including $E$, and $D$ the compensation, all in samples. The raw event time is $P+W+U$. The nearest 32-sample boundary, with ties going to the earlier one, is

$$
A(t)=32\left\lfloor (t+15)/32\right\rfloor.
$$

For subsequent updates [Rosella](../module/rosella_binaural_renderer/README.en.md#input-frames-and-metadata) and DAMF schedule each block at $A(P+W+U+D)$. ADM uses all position blocks for programmes carrying object mode commands and the first block per update otherwise. The [Dolby equal-power implementation](../module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.en.md) preserves the legacy schedule $A(P+D_s+E+U)$ with a separately configurable speaker offset $D_s$. This counts the element offset twice and omits the outer offset. With $P = 1536$, $W = 20$, $E = U = 4$, $D_s = D = 1473$ the first rule gives 3040 and the speaker rule gives 3008. The difference is in event timing. Keep the original fields intact.

Rosella samples the position every 512 samples. A ramp starting at 3008 and lasting 256 samples has advanced by $(3072 - 3008)/256 = 1/4$ at the next query. The renderer compensates its own [filter-bank delay](../module/rosella_binaural_renderer/docs/rosella-binaural-math.en.md) separately.

## Per-object binaural modes

Set `scene.objects[i].blocks[b].render.binaural_mode` to an `audio::BinauralMode` value. Off (0) routes dry stereo, Near (1), Far (2) and Mid (3) select distance profiles. An absent command (`std::nullopt`) holds that object's previous mode, initially the renderer's configured profile (default Mid). The non-LFE declaration order and PCM planes stay unchanged. A mode change can accompany an unchanged position. Supply the full target state for the other properties of each block.

A command at coded time $P+W+U=0$ covers pre-roll from sample zero. Other commands apply at $P+W+U+D$, with the last explicit command winning on a tie. Neither position rounding nor the position ramp applies. For pre-aligned, cropped PCM use $D=0$ and submit the mode in effect at the edit point as the initial value.

AC-4 A-JOC producers resolve each substream's common header first per [ETSI TS 103 190-2, Tables 120a, 120b and 121](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=203). Common `hp_operation_mode` values 0, 1 and 2 force Off, Near and Far. Value 3 selects per-object control, where `hp_render_mode_obj` value 3 means Mid. Send explicit Mid when the header disables headphone metadata or an initial non-differential block omits the mode. A differential omission holds the previous mode.
