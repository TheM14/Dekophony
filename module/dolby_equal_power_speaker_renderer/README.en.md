# Dolby Equal-Power Speaker Renderer

[中文](README.md) · [Standalone build](#standalone-build) · [C++ interface](#component-boundaries) · [Layouts & channel order](#output-and-channel-order) · [Shared C library](#shared-library-c-abi-v1) · [Mathematics](docs/dolby-equal-power-speaker-renderer-math.en.md) ([中文](docs/dolby-equal-power-speaker-renderer-math.md))

This module implements the Dolby equal-power loudspeaker rendering algorithm, rendering object audio with spatial metadata to 12 loudspeaker layouts from 2.0 to 9.1.6. Inputs come from [JOC Rebuilder](../joc_rebuilder/README.en.md), [Multichannel PCM Source](../multichannel_pcm/README.en.md), or caller-constructed [`ObjectAudioFrame`](../../docs/object-audio.en.md) values, supporting dynamic objects, fixed Beds, ISF sound fields, programme trim, and cross-frame gain ramps.

"Equal-power" refers to point-source panning between adjacent speakers: halfway between two speakers, each receives amplitude $1/\sqrt{2}$ so squared gains sum to 1. Programme trim, surround downmix, and coherent summation of multiple objects can still change output levels.

Input is 48 kHz planar `float32`; output is interleaved `float64` at the same sample rate and sample count.

## Standalone build

Run from the repository root. Requires CMake 3.20+, a C++20 compiler, and repository public headers. Layouts and ISF tables compile directly into the module—no FFmpeg, bitstream parsers, JOC Rebuilder, binaural renderer, or external acoustic assets are needed:

```sh
cmake -S module/dolby_equal_power_speaker_renderer -B build/dolby-equal-power -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/dolby-equal-power --config Release
ctest --test-dir build/dolby-equal-power -C Release --output-on-failure
```

## Minimal example

Link CMake target `dolby_equal_power_speaker_renderer`. The snippet places a unity-gain point object at front left (`qx = 0`) and feeds a 0.25 impulse; the first stereo pair outputs `(0.25, 0.0)`:

```cpp
#include "dekophony/dolby_equal_power_speaker.h"

int main() {
    dekophony::dolby_equal_power::Renderer implementation;
    dekophony::speaker::Renderer& renderer = implementation;
    dekophony::speaker::Options options;
    options.layout = "2.0";
    if (!renderer.open(options).ok()) { return 1; }

    dekophony::audio::ObjectAudioFrame frame;
    frame.frame_samples = 32;
    frame.object_count = 1;
    frame.pcm_planar.resize(64);  // Plane 0 = LFE, plane 1 = object
    frame.pcm_planar[32] = 0.25f;
    auto& scene = frame.metadata.emplace();
    scene.object_count = scene.block_count = 1;
    scene.blocks.push_back({0, 0});
    scene.objects.resize(1);
    scene.objects[0].blocks.emplace_back().render.qx = 0;

    std::vector<double> pcm;
    if (!renderer.render(frame, pcm).ok()) { return 2; }
    return pcm.size() == 64 && pcm[0] == 0.25 && pcm[1] == 0.0 ? 0 : 3;
}
```

## Component boundaries

The layout tables, trim curves, warp modes, and scheduling rules below are specific to the Dolby equal-power implementation.

[`dekophony::speaker::Renderer`](../../include/dekophony/speaker_renderer.h) defines the generic C++20 interface (`Options`, `Layout`, `open`, `render`, `render_view`, `reset`). Static library `dolby_equal_power_speaker_renderer` supplies `dekophony::dolby_equal_power::Renderer` and its layout lookup helpers. Each instance handles one programme sequentially on the caller's thread, purely in memory.

| Operation | Contract |
|---|---|
| `dekophony::dolby_equal_power::layouts()` | Returns `std::span<const dekophony::speaker::Layout>` with static lifetime. |
| `dekophony::dolby_equal_power::find_layout(name)` | Exact dotted layout match; returns `nullptr` if unknown. |
| `open(options)` | Requires `options.layout`. Resets to sample 0 on success; preserves prior state on failure. |
| `layout()`, `output_channels()` | Active layout descriptor and channel count (`nullptr` / `0` before `open`). |
| `render(frame, pcm)` | Borrows `frame` read-only and overwrites caller's `std::vector<double>&` without retaining pointers. |
| `render_view(view, pcm)` | Consumes [`ObjectAudioFrameView`](../../docs/object-audio-abi.md) along the identical rendering timeline. |
| `reset()` | Keeps layout and offset, restores `initial_trim`, and clears target matrices, ramps, cached ISF bases, and sample counters. |

## Inputs and state

- `sample_rate` is fixed at 48000 Hz; `pts_samples` starts at 0 and advances by each frame's positive `frame_samples` (short frames supported). Callers must supply finite PCM.
- `pcm_planar` holds `object_count + 1` equal-length `float32` planes (plane 0 reserved for LFE, zero-filled when absent); slot count is not restricted to 15.
- Omitting `metadata` continues existing targets and ramps (prior to the first target, full-band gains are zero while plane 0 passes directly to LFE if present). A zero-declaration scene does not clear previous targets; silence via `not_active` or zero PCM.
- `Scene::objects` lists Bed, ISF, and dynamic declarations in order, each with `block_count` states matching `blocks`. LFE and LFE2 share plane 0; remaining declarations map sequentially from plane 1. Unpaired declarations still update gains (contributing zero audio); unpaired PCM planes are ignored. Changing declaration count or plane mapping resets gain matrices.
- Coordinates, size, and divergence use Q15 (`[0, 32767]` horizontally/size/divergence, `[-32767, 32767]` elevation); defaults are active front-center point source with `gain_q = 4096`. `size_mode = 1` replicates one value across all three axes; public rendering imposes no object-size budget limit.

### Timing and calibration

When `Options::metadata_offset` is unset, the frame's `object_delay_samples` is used; an explicit value (including 0) replaces it. Valid range with metadata is `[0, frame_samples]` samples.

This renderer retains the legacy local alignment time `metadata_offset + Scene::sample_offset + blocks[b].block_offset_samples` (counting `Scene::sample_offset` twice and ignoring `outer_offset`; custom callers may set `sample_offset = 0` and specify offsets via `block_offset_samples`). Targets snap to the nearest 32-sample programme grid (ties earlier); pending targets beyond frame end commit sequentially to ramp state at frame end (see [Mathematics §9](docs/dolby-equal-power-speaker-renderer-math.en.md)).

`Options::initial_trim` sets initial `ProgramTrim` (default warp 0 and layout default trim). `Scene::has_trim` replaces active trim for newly computed targets without retroactively recomputing past matrices. `disable_per_object` covers declarations 0–15.

For 4.0, 5.1, 5.1.2, and 5.1.4, `ProgramTrim::warp_mode` selects:

| Value | Behavior |
|---|---|
| 0 | Direct panning on the target layout. |
| 1 | Maps floor longitudinal coordinate to $Y' = \min(2Y, 1)$ prior to panning; height and trim keep raw $Y$. |
| 2 | Pans raw coordinates on an intermediate layout (6.0 / 7.1 / 7.1.2 / 7.1.4) and applies PLIIx surround downmix. |
| 3 | Pans raw coordinates on an intermediate layout and applies Standard (Lo/Ro) same-side surround downmix. |

All other layouts pan directly. Trim configuration is always selected by the final target layout (including 4.0 when using 6.0 as intermediate layout). See [Mathematics §8 and §10](docs/dolby-equal-power-speaker-renderer-math.en.md).

## Output and channel order

Given $N$ input samples and $J$ output channels, `render` outputs $NJ$ `float64` samples indexed as `pcm[n * J + k]` matching `layout()->channels[k]` (zero-based). No padding, draining, limiting, or normalization is performed; amplitudes may exceed 1.

| Layout | Interleaved PCM channel order |
|---|---|
| 2.0 | L, R |
| 3.1 | L, R, C, LFE |
| 4.0 | L, R, Lrs, Rrs |
| 5.1 | L, R, C, LFE, Ls, Rs |
| 6.0 | L, R, Ls, Rs, Lrs, Rrs |
| 7.1 | L, R, C, LFE, Lrs, Rrs, Ls, Rs |
| 5.1.2 | L, R, C, LFE, Ls, Rs, Ltm, Rtm |
| 5.1.4 | L, R, C, LFE, Ls, Rs, Ltf, Rtf, Ltr, Rtr |
| 7.1.2 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltm, Rtm |
| 7.1.4 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr |
| 9.1.4 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr, Lw, Rw |
| 9.1.6 | L, R, C, LFE, Lrs, Rrs, Ls, Rs, Ltf, Rtf, Ltr, Rtr, Ltm, Rtm, Lw, Rw |

Note that 7.1 and 9.1 layouts output rear surrounds (`Lrs, Rrs`) before side surrounds (`Ls, Rs`), and 9.1.6 outputs top rears before top middles. The [WAV writer](../../core/task/wav_writer.cpp) uses `WAVE_FORMAT_EXTENSIBLE` with `dwChannelMask = 0` above two channels, preserving this exact channel order.

## Errors and recovery

Check `Status::ok()` on `open`, `render`, and `reset`, and discard outputs on failure:

| Error | Common causes |
|---|---|
| `DEKOPHONY_ERR_STATE` | Rendering or resetting before `open`. |
| `DEKOPHONY_ERR_LAYOUT_UNSUPPORTED` | Empty or unknown layout name. |
| `DEKOPHONY_ERR_INVALID_ARGUMENT` | Invalid frame shape, non-contiguous PTS, Q15 or offset out of range, warp outside 0–3, non-finite trim, or balance outside $[-1, 1]$. |
| `DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT` | Bed count/label mismatch, inconsistent group counts, or ISF config mismatch. |
| `DEKOPHONY_ERR_NOT_SUPPORTED` | Reserved global trim mode on a trim-enabled layout. |

Pre-render validation errors allow retrying the corrected frame; mid-render structural errors require calling `reset()` and restarting from sample 0.

## File tasks, streaming, and C++ migration

[File tasks](../../core/task/task.cpp) probe trim from the first 64 frames as `initial_trim`; [C streams](../../core/stream/stream.cpp) accept updates per frame (`speaker_metadata_offset = 0` selects 1473 for JOC/legacy streams, 0 for multichannel PCM, or frame `object_delay_samples` for `IN_OBJECT_FRAME`), convert output to `float32`, and pad multichannel PCM tail frames to 1536 samples. Callers migrating from direct `dekophony::speaker::Renderer` construction should include `dekophony/dolby_equal_power_speaker.h`, construct `dekophony::dolby_equal_power::Renderer`, and link `dolby_equal_power_speaker_renderer`. Custom speaker renderers subclass `dekophony::speaker::Renderer` and wire into [`core/speaker_backend.cpp`](../../core/speaker_backend.cpp). Legacy `ejoc_speaker_*` ABI 6 entries forward through [`core/api/speaker_legacy.cpp`](../../core/api/speaker_legacy.cpp).

## Shared library C ABI v1

Link `dekophony_equal_power` and include [`dekophony_equal_power.h`](include/dekophony_equal_power.h). Verify `dekophony_equal_power_abi_version()`, query layouts via `dekophony_equal_power_layout(name, &channels)` (0 = unsupported; channel name pointers remain valid until unload), and open sessions via `dekophony_equal_power_create(name, offset, trim, &session)` (`offset == NULL` uses frame delay; non-NULL pointing to 0 overrides explicitly).

Allocate at least `frame_samples * channels` doubles per frame and call `dekophony_equal_power_render(session, &frame, pcm, capacity)` (borrowing both buffers synchronously). Call `dekophony_equal_power_reset` before reuse, `dekophony_equal_power_destroy` to release, and copy `dekophony_equal_power_last_error(&stage)` immediately on the same thread on error.

## Implementation and verification

- [Mathematical model](docs/dolby-equal-power-speaker-renderer-math.en.md) derives panning, trim, Bed/ISF routing, downmixes, gain ramps, and worked numerical examples.
- [`dolby_equal_power_speaker.h`](include/dekophony/dolby_equal_power_speaker.h), [renderer tests](tests/test_speaker_renderer.cpp), and [ISF table tests](tests/test_speaker_isf.cpp) document and verify full behavior.
