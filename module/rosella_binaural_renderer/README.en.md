# Rosella Binaural Renderer

[中文](README.md) · [File rendering](#file-rendering) · [Standalone build](#standalone-build) · [C++ interface](#c-interface) · [Shared C library](#shared-c-library-interface) · [Mathematics](docs/rosella-binaural-math.en.md)

Rosella renders [`ObjectAudioFrame`](../../docs/object-audio.en.md) streams into 48 kHz interleaved stereo `float64` PCM. It reads object trajectories, LFE, and a listener-supplied `.personalized_headphone` model directly—providing Near, Mid, and Far distance profiles and two embedded filterbanks—without intermediate speaker panning. Inputs may originate from [JOC Rebuilder](../joc_rebuilder/README.en.md), [Multichannel PCM Source](../multichannel_pcm/README.en.md), or caller-constructed object frames.

## File rendering

```sh
dekophony input.m4a --binaural --personalized-headphone "HRTF/listener.personalized_headphone" -o headphones.wav
dekophony input.m4a --binaural --binaural-mode near --rosella-filterbank 2
```

When no path is given (or `--personalized-headphone` is omitted), the CLI looks for `HRTF/binaural.personalized_headphone` next to the executable and fails if missing. Model and filterbank flags apply only to binaural rendering.

`--binaural-mode` defaults to `mid`. `near` sets zero room send; `mid` and `far` use their respective model distance profiles for both direct sound and room reverberation. LFE always enters both ears through a fixed low-frequency response. The CLI accepts only distance profiles for Rosella. Individual objects may select Off in the input scene.

`--rosella-filterbank` selects `1` (Public, default) or `2` (Captured). Both coefficient sets are built in. The renderer compensates for a delay of 961 samples with Public and 448 with Captured.

The [scaled adjoint construction](docs/rosella-binaural-math.en.md#8-synthesis-from-77-hybrid-bands-to-stereo-pcm) reproduces the Public bank’s 10-tap QMF synthesis operator numerically. The 13 taps refer to its low-band hybrid filters.

`--binaural-format` defaults to `float32` (optional `int24`). See [Buffering and host integration](#buffering-and-host-integration) for tail parameters across JOC file tasks and WAV inputs.

## Standalone build

Requires CMake 3.20+ and a C++20 compiler. FFTs, filterbank tables, and [SIMD runtime dispatch](src/simd/README.en.md) are self-contained inside this module—building and running basic tests requires no acoustic model, JOC decoder, or speaker renderer. Run from the repository root:

```sh
cmake -S module/rosella_binaural_renderer -B build/rosella -DCMAKE_BUILD_TYPE=Release
cmake --build build/rosella --config Release
ctest --test-dir build/rosella -C Release --output-on-failure
```

End-to-end rendering requires a listener-supplied 48 kHz `.personalized_headphone` file (not distributed with the project). Pass `-DDEKOPHONY_TEST_ROSELLA_MODEL:FILEPATH="/path/to/binaural.personalized_headphone"` at configure time to enable dual-filterbank end-to-end tests. Build the standalone shared library alone with `cmake --build build/rosella --config Release --target dekophony_rosella`.

## C++ single-frame example

Include this directory via `add_subdirectory` and link static target `rosella_binaural_renderer`. For multi-frame streams, call `render` repeatedly, append each returned buffer, and call `finish` once at EOF:

```cpp
#include "dekophony/rosella_binaural.h"

dekophony::Status render_one(const std::string& path, const dekophony::audio::ObjectAudioFrame& frame,
                             std::vector<double>& output) {
    dekophony::rosella::Options options;
    options.model_path = path;
    std::unique_ptr<dekophony::binaural::Renderer> renderer;
    auto status = dekophony::rosella::create(options, renderer);
    if (!status.ok()) { return status; }

    status = renderer->render(frame, output);
    if (!status.ok()) { return status; }
    std::vector<double> end;
    status = renderer->finish(end);
    if (status.ok()) { output.insert(output.end(), end.begin(), end.end()); }
    return status;
}
```

Short programmes may emit their first stereo samples only during `finish` (see [Buffering and host integration](#buffering-and-host-integration)).

## C++ interface

[`dekophony::binaural::Renderer`](../../include/dekophony/binaural_renderer.h) consumes `audio::ObjectAudioFrame` or its read-only view with any active object count. Each instance handles one programme sequentially via `std::unique_ptr<Renderer>`.

| Method | Contract on success |
|---|---|
| `render(frame, stereo)` | Borrows `frame` synchronously and overwrites `stereo` with any newly ready samples (may be empty while buffering). |
| `render_view(view, stereo)` | Accepts `audio::ObjectAudioFrameView` restored from the [object audio C ABI](../../docs/object-audio-abi.md) on the same timeline. |
| `finish(stereo)` | Drains buffered audio and reverberation tail into `stereo` (empty on empty programmes or repeated calls; call `reset` before rendering again). |
| `reset()` | Keeps model and options; clears sample clock, metadata timeline, filter states, pending buffers, and finished flag to restart at PTS 0. |
| `stats()` | Returns per-channel input samples received, scenes scheduled, object target changes (excluding initial backfill), and compensated filterbank latency. |

Output is 48 kHz interleaved `std::vector<double>` ordered `L0, R0, L1, R1, …` (`samples_per_ear = size() / 2`). Amplitudes may exceed 1 without scaling, clipping, or WAV formatting; concatenate chunks in order rather than truncating to input frame length.

## Input frames and metadata

- `sample_rate = 48000`, `frame_samples = N > 0`, `object_count = M`, with `(M + 1) * N` planar `float32` samples (plane 0 = LFE, zero if absent). `M` may be 0 or exceed 15, but must remain constant within a programme (`reset` before changing `M`).
- `pts_samples` starts at 0 and advances by each frame's actual `N` (variable frame sizes and short final frames are accepted). Callers must provide finite PCM and valid coordinates.
- Missing `metadata` retains prior positions. Present scenes pair with planes via `audio::object_indices` (skipping LFE/LFE2); pure-Bed streams read fixed coordinates from `program.bed_labels`.
- Dynamic objects use `qx/qy/qz`, `enable_elevation`, and `not_active` (default `ObjectRenderState` sits at front center; inactive blocks hold previous position; sceneless programmes render at origin). Object `gain_q`, size, zones, and speaker trim are not applied here (see [Mathematics §2](docs/rosella-binaural-math.en.md)).
- `outer_offset` must be non-negative when a scene is present. Coded position event time is `pts_samples + outer_offset + block_offset_samples` (already including element offset). The first scene's first block backfills to sample 0 before processing starts; subsequent blocks add `object_delay_samples`, snap to the nearest 32-sample grid (ties earlier; see [common timing](../../docs/object-audio.en.md#reference-delay-and-event-time)), and apply `ramp_duration_samples`. Upstream supplies object alignment delay; Rosella adds no JOC constant of its own.
- Set [per-object modes](../../docs/object-audio.en.md#per-object-binaural-modes) through `scene.objects[i].blocks[b].render.binaural_mode`. Omission holds the last value. For example, `render.binaural_mode = audio::BinauralMode::Off` selects dry equal-power stereo panning for that object. Changes take effect at individual input samples, independently of position ramps. Each distance retains its filter history and the room tail decays naturally. C clients use [object frame ABI v2](../../docs/object-audio-abi.md).

## Factory and configuration

Call [`dekophony::rosella::create(options, renderer, summary)`](include/dekophony/rosella_binaural.h). On success, `renderer` owns the loaded model and optional `summary` receives a description; failures leave `renderer` untouched and report diagnostics via [`Status`](../../include/dekophony/status.h).

| `Options` field | Values and default |
|---|---|
| `model_path` | Required UTF-8 file path (the factory performs no directory search). |
| `profile` | `Profile::Near` (1), `Far` (2), or `Mid` (3, default) as the initial profile of each full-band object. |
| `filterbank` | `Filterbank::Public` (1, default, 961-sample compensation) or `Captured` (2, 448 samples). |
| `tail_seconds` | Default `5.0`; non-negative finite seconds (even `0` includes the guard block and latency drain). |

The `.personalized_headphone` JSON supplies directional fields, interaural geometry, distance parameters, and the internal room model under `personalized_hrtf.virtualizer_parameters.rosella_coefficients`, validated for `rp` marker, length, and checksum. Supported models are 48 kHz Table A+B (without Table C): Table A dimension 64, 3 options, scalar $< 0.5$; Table B with 20 phase flags and 36 directional basis terms. Raw `rp` binaries and other table variants are unsupported. The model loads once at creation and survives `reset()`.

### Errors and recovery

| Condition | Error code and handling |
|---|---|
| Invalid options, bad frame shape/PTS, mid-programme plane-count change | `DEKOPHONY_ERR_INVALID_ARGUMENT` (retryable if rejected prior to committing scene state). |
| Missing model, read failure, malformed JSON/data, unsupported table variant | `DEKOPHONY_ERR_HRTF_NOT_FOUND`, `DEKOPHONY_ERR_IO`, `DEKOPHONY_ERR_HRTF_FORMAT`, `DEKOPHONY_ERR_NOT_SUPPORTED`. |
| Regressing event time, overlapping ramps, late first scene | `DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT` (timeline may be partially updated; `reset` and replay). |
| Input after `finish`, or calls after unrecovered timeline error | `DEKOPHONY_ERR_STATE` (discard failed outputs). |

## Shared C library interface

[`dekophony_rosella`](include/dekophony_rosella.h) shares the C++ implementation and runs independently of `dekophony_core`. Linking `dekophony_rosella` via CMake propagates include paths; manual builds add this module's `include/` plus repository `include/`, link `dekophony_rosella.lib` on Windows, and deploy the matching `dekophony_rosella.dll`.

1. Verify `dekophony_rosella_abi_version() == DEKOPHONY_ROSELLA_ABI_VERSION` (v1 covers Rosella config/stats; input frames validate against object audio ABI v1).
2. Initialize via `dekophony_rosella_config_init`, set UTF-8 `model_path`, and create the session (`dekophony_rosella_model_summary` returns a borrowed UTF-8 summary valid until session destruction).
3. `profile` defaults to `DEKOPHONY_ROSELLA_MID` (`NEAR`/`FAR` available), `filterbank` defaults to `DEKOPHONY_ROSELLA_PUBLIC` (`CAPTURED` available), and explicit `tail_seconds = 0` still drains filterbank latency.
4. Submit frames from PTS 0 via `dekophony_rosella_render` (borrowing input synchronously), drain via `dekophony_rosella_finish`, reuse via `dekophony_rosella_reset`, and inspect counts via `dekophony_rosella_get_stats`.

### Buffer ownership

Create reusable output buffers via `dekophony_rosella_pcm_create`. Each successful `render` or `finish` replaces the target buffer's contents; `dekophony_rosella_pcm_data(pcm, &pairs)` returns a read-only pointer to `2 * pairs` interleaved doubles (`NULL, 0` when empty). Buffers are owned by the library and remain readable even after resetting or destroying the renderer until overwritten or destroyed via `dekophony_rosella_pcm_destroy`. For asynchronous writing, pass a filled buffer handle to the writer thread and render into a second buffer; never read and write the same buffer concurrently. Destroy all buffers and sessions before unloading the shared library.

### Minimal C example

```c
#include "dekophony_rosella.h"

int32_t render_one(const char* path, const dekophony_object_frame* frame,
                   void (*consume)(const double* samples, uint64_t pairs)) {
    dekophony_rosella_renderer* renderer = NULL;
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    config.model_path = path;
    int32_t code = dekophony_rosella_create(&config, &renderer);
    if (code != DEKOPHONY_OK) return code;

    dekophony_rosella_pcm* pcm = dekophony_rosella_pcm_create();
    if (!pcm) {
        dekophony_rosella_destroy(renderer);
        return DEKOPHONY_ERR_OUT_OF_MEMORY;
    }
    code = dekophony_rosella_render(renderer, frame, pcm);
    if (code == DEKOPHONY_OK) {
        uint64_t pairs;
        const double* samples = dekophony_rosella_pcm_data(pcm, &pairs);
        if (pairs) consume(samples, pairs);
        code = dekophony_rosella_finish(renderer, pcm);
        if (code == DEKOPHONY_OK) {
            samples = dekophony_rosella_pcm_data(pcm, &pairs);
            if (pairs) consume(samples, pairs);
        }
    }
    dekophony_rosella_pcm_destroy(pcm);
    dekophony_rosella_destroy(renderer);
    return code;
}
```

Status codes are fixed-width `int32_t` ([`error.h`](../../include/dekophony/error.h)); on failure, discard output and copy `dekophony_rosella_last_error(&stage)` on the same thread before the next status-returning call.

## Buffering and host integration

Rosella executes in 98304-sample batches: with 1536-sample frames, the first 63 calls may emit zero samples and frame 64 emits the first latency-compensated batch; `finish` drains partial batches and tail while stripping internal 512-sample block padding (exact formulas in [Mathematics §9](docs/rosella-binaural-math.en.md)). `--binaural-chunk-frames` is a no-op compatibility flag.

In [core library](../../docs/integration.md) file tasks and C streams, `binaural_mode` values `1, 2, 3` select Near, Far, Mid (`0` defaults to Mid) and `rosella_filterbank = 0` selects Public; standalone C and C++ APIs require explicit valid enum values.

| Entry point | Buffering, draining, and tail behavior |
|---|---|
| JOC file task | `operation = DEKOPHONY_OP_BINAURAL`. Converts to `float32` and trims trailing near-silence below `--binaural-tail-threshold` (default $10^{-8}$); `--binaural-tail-seconds` defaults to 5 s (0 selects default for both). |
| C stream | `output = DEKOPHONY_STREAM_OUT_BINAURAL`. `IN_OBJECT_FRAME` renders actual lengths; direct [multichannel PCM](../multichannel_pcm/README.en.md#input-configuration) pads short tail frames to 1536 (`samples_in` counts real input). Tail defaults to 5 s; set `reserved_binaural_flags = DEKOPHONY_STREAM_F_EXPLICIT_TAIL` to honor literal `binaural_tail_seconds` including 0. |
| [CLI WAV input](../multichannel_pcm/README.en.md#cli-wav-input) | Defaults to a 2 s tail and accepts an explicit 0 matching C++ `tail_seconds = 0`. |

The core ABI is 8, the file task configuration is v6 and the low-level [`ejoc_*` ABI](../../include/eac3joc_core.h) is 6. Legacy binaural functions accepting raw directional fields, complex gains, or `.jochrtf` room coefficients have been removed. Hosts using them must migrate to the file task, C stream, or standalone Rosella APIs with a `.personalized_headphone` model and relink.

## Replacing the binaural renderer

Implement `dekophony::binaural::Renderer` (`render`, `finish`, `reset`, `stats`, and optionally `render_view` for zero-copy borrowing). To swap the core library's default backend, update the [binaural adapter](../../core/binaural_backend.cpp) and link target; sources, speaker rendering, and master export remain decoupled.

## Tests and references

[C++ tests](tests/test_rosella_binaural.cpp) · [C ABI cross-check](tests/test_rosella_abi.cpp) · [SIMD and dispatch](src/simd/README.en.md) · [Third-party notices](../../THIRD_PARTY_NOTICES.md)
