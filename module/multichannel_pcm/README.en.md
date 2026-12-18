# Multichannel PCM Source

[中文](README.md) · [WAV examples](#wav-rendering-examples) · [Standalone build](#standalone-build) · [Input configuration](#input-configuration) · [C++ call order](#call-order-and-ownership) · [Shared C library](#shared-library-c-abi-v1) · [Mathematics](docs/multichannel-pcm-math.en.md)

[`dekophony::multichannel::PcmSource`](include/dekophony/multichannel_pcm.h) maps conventional 2.0, 5.1, or 7.1 interleaved PCM into fixed-position point objects. Each full-band channel stays discrete while LFE moves to plane 0. Output shares [`ObjectAudioFrame`](../../docs/object-audio.en.md) with [JOC Rebuilder](../joc_rebuilder/README.en.md) and feeds either the speaker or binaural renderer directly.

Inputs are 48 kHz interleaved `float32` programme PCM—no syncframes, JOC matrices, or OAMD payloads are required. The module synthesizes fixed spatial metadata with optional custom coordinates and uniform gain; it performs no source separation, upmixing, or rendering. WAV I/O and resampling belong to the caller.

## WAV rendering examples

After [building the CLI](../../README.en.md#build-and-run) from the repository root, render WAV files directly (the second command also requires a headphone model):

```sh
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony mix.wav --input-layout 5.1 --binaural --personalized-headphone listener.personalized_headphone -o headphones.wav
```

## Standalone build

Requires CMake 3.20+, a C++20 compiler, and repository public headers. No JOC stream, renderer, or HRTF dependency. Run from the repository root:

```sh
cmake -S module/multichannel_pcm -B build/pcm-source -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/pcm-source --config Release
ctest --test-dir build/pcm-source -C Release --output-on-failure
```

## Minimal example

Link CMake target `multichannel_pcm`. The snippet pushes one 6-channel sample instant and calls `finish()` so the short frame is emitted immediately:

```cpp
#include "dekophony/multichannel_pcm.h"

int main() {
    dekophony::multichannel::PcmSource source;
    dekophony::multichannel::Options options;
    options.layout = "5.1";
    const float pcm[] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
    dekophony::audio::ObjectAudioFrame frame;
    if (!source.open(options).ok() || !source.push(pcm).ok() ||
        !source.finish().ok() || !source.pull(frame).ok()) {
        return 1;
    }
    return frame.valid() && frame.object_count == 5 &&
           frame.plane(0)[0] == 0.4f && frame.plane(4)[0] == 0.5f ? 0 : 1;
}
```

## Input configuration

| `Options` field | Default | Contract |
|---|---|---|
| `layout` | `"auto"` | Empty string or `"auto"` infers layout from channel count; explicit names listed below. |
| `channels` | 0 | Required when `"auto"`; optional with explicit layout (non-zero must match). |
| `sample_rate` | 48000 | Hz; resample other rates prior to submission. |
| `gain_db` | 0 | Uniform gain in dB applied to all channels including LFE (must produce finite `float32`). |
| `positions` | Empty | Uses presets when empty; overrides supply one `Position{x, y, z}` per non-LFE channel in input order, each axis in $[-1, 1]$ (+right, +forward, +up). |

`layouts()` enumerates built-in layouts and `find_layout(name, channels)` returns a static descriptor pointer or `nullptr`. `Options::layout` is a string view whose storage must remain valid until `open()` returns.

| Layout | Interleaved input order per instant | `object_count` | Output plane order (from plane 0) |
|---|---|---:|---|
| 2.0 | FL FR | 2 | Silent LFE, FL, FR |
| 5.1 | FL FR FC LFE BL BR | 5 | LFE, FL, FR, FC, BL, BR |
| 7.1 | FL FR FC LFE BL BR SL SR | 7 | LFE, FL, FR, FC, BL, BR, SL, SR |

Automatic inference inspects channel count only and assigns 6-channel inputs to back surrounds (BL/BR)—distinct from [E-AC-3 Decoder's 5.1 carrier layout](../eac3_decoder/README.en.md#pcm-frame-format-and-channel-order) (Ls/Rs). Override `positions` if your 5.1 surrounds sit directly at the sides:

```cpp
dekophony::multichannel::Options options;
options.layout = "5.1";
options.positions = {{-1, 1, 0}, {1, 1, 0}, {0, 1, 0},
                     {-1, 0, 0}, {1, 0, 0}};
```

## Call order and ownership

1. `open(options)` validates configuration and resets the clock to sample 0 (`layout()` returns `nullptr` until opened; reopening discards prior buffered input).
2. `push(interleaved)` takes `std::span<const float>` measured in **float elements** (must be a multiple of channel count), copies all samples before returning, and accepts arbitrary chunk sizes.
3. Drain frames with `pull(frame)` while `ready()` is true (standard frames are 1536 samples per plane; `frame` owns its PCM and metadata).
4. `finish()` closes input idempotently; drain remaining frames until `!ready()` (a trailing partial frame emits at its actual sample count; empty or frame-aligned streams emit no extra frame).
5. `reset()` preserves layout, positions, and gain while clearing buffers and resetting sample count to 0 so the next frame re-emits the initial scene.

Check `Status::ok()` on every call (`DEKOPHONY_ERR_INVALID_ARGUMENT` for bad config or partial-instant spans; `DEKOPHONY_ERR_STATE` for unopened, post-finish pushes, or unready pulls). Instances are independent and must be used sequentially.

## Object frames and metadata

`pcm_planar` concatenates output planes consecutively, `pts_samples` advances by each frame's actual `frame_samples`, and both `outer_offset` and `object_delay_samples` are 0. The first frame emits a `Scene` with a single block effective at sample 0: full-band channels use `kDynamic` with fixed coordinates, `gain_q = 4096`, and zero size, divergence, and ramp; when LFE exists, a `kBed` (`kLfe`) entry precedes them. Use `audio::object_indices(scene)` to pair declarations with planes. Subsequent frames omit `metadata` and inherit the initial scene.

## C streaming and tail padding

- Select `DEKOPHONY_STREAM_IN_PCM_LAYOUT` in [`dekophony_stream.h`](../../include/dekophony_stream.h), passing `channels`, `sample_rate = 48000`, and per-channel `sample_count`. `DEKOPHONY_STREAM_OUT_OBJECT_FRAME` callbacks receive actual tail-frame lengths.
- Direct-rendered speaker/Rosella streams and `DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` zero-pad a short final frame to 1536 samples per plane (and pad unused planes to 16 for `PCM_OBJECTS16`), while `samples_in` counts true input samples only. Both default metadata delays are 0.

## CLI WAV input

The [CLI](../../core/cli/dekophony.cpp) enables the [WAV path](../../core/cli/multichannel/render_wav.cpp) when it detects a WAV header or when `--input-layout` is given. Supports 16/24/32-bit integer and 32/64-bit float RIFF, RF64 and BW64 WAV (including `WAVE_FORMAT_EXTENSIBLE`), with reading and [resampling](../../core/cli/multichannel/pcm_resampler.cpp) in the CLI and rendering via `dekophony_stream_*`. Run `dekophony --list-input-layouts` to list presets.

| Aspect | Rule |
|---|---|
| Input layout | `--input-layout auto` infers from channel count, or specify `2.0`, `5.1`, `7.1`. Reads in table order, ignoring WAV channel masks. |
| Speaker output | `--speaker-layout` renders to any [supported speaker layout](../dolby_equal_power_speaker_renderer/README.en.md#output-and-channel-order) and strips tail alignment padding to preserve actual 48 kHz length. |
| Binaural output | Default output for WAV input (`--binaural`), defaulting to `HRTF/binaural.personalized_headphone`, Mid profile, Public filterbank, and 2 s tail limit (explicit 0 matches C++ `tail_seconds = 0`). |
| Sample rate & gain | Renders at 48 kHz; resamples input if different; `--output-rate` accepts Hz or `input` (default 48000); `--gain-db` applies at the PCM source. |
| Timing & formatting | Both metadata delays default to 0; `--duration` rounds up to 1536-sample blocks at 48 kHz; defaults to `float32` (`--speaker-format int24` / `--binaural-format int24`, `--clip-action`, `--dry-run`). |

Legacy aliases `--layout`, `--model`, `--mode`, `--filterbank`, `--tail-seconds`, and `--list-layouts` map to `--input-layout`, `--personalized-headphone`, `--binaural-mode`, `--rosella-filterbank`, `--binaural-tail-seconds`, and `--list-input-layouts`. This path produces rendered WAVs only (no OAMD, master export, or JOC JSON reports) and loads a regular WAV file into memory.

With [standard input](../../README.en.md#reading-audio-from-stdin), the CLI reads 48 kHz WAV or interleaved `f32le` in blocks. A WAV `data` size of `0xffffffff` without a usable `ds64` length means to read until EOF. Raw PCM requires `--input-layout`. The final sample frame must contain all channels. Output stays at 48 kHz. Float32 blocks go straight to a temporary WAV. The CLI finalizes its header and replaces the destination on success. For int24, rendered samples are spooled until the full programme peak is known.

## Shared library C ABI v1

Link `dekophony_multichannel_pcm` and include [`dekophony_multichannel_pcm.h`](include/dekophony_multichannel_pcm.h) (`dekophony_multichannel_pcm_*`). Check `abi_version()`, enumerate static layouts via `layout(index, &channels)`, and open a session via `create` with layout name, channels, gain dB, and optional non-LFE positions (`NULL, 0` for presets).

`push` counts per-channel samples and copies before returning; while `ready` is true, `pull` returns a borrowed [object audio C ABI v1](../../docs/object-audio-abi.md) frame valid until the next `pull`, `reset`, or `destroy`. Call `finish` at EOF and drain remaining frames (actual short tail length preserved). Read `last_error(&stage)` on the same thread after any failure, and release sessions with `destroy`.

## Implementation and verification

- [Mathematical model](docs/multichannel-pcm-math.en.md) derives the permutation matrix, Q15 coordinate quantization, and frame timing.
- [Public header](include/dekophony/multichannel_pcm.h) and [standalone tests](tests/test_multichannel_pcm.cpp) provide complete usage examples.
