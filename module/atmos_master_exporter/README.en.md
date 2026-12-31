# Dolby Atmos Master Exporter

[中文](README.md) · [CLI usage](#command-line-usage) · [Standalone build](#standalone-build) · [C++ interface](#c20-object-frame-interface) · [Shared C library](#shared-library-c-abi-v1) · [C file tasks](#c-file-tasks) · [Track mapping & compatibility (ZH)](docs/object-export.md)

Dolby Atmos object-audio master exporter writing in-memory [`ObjectAudioFrame`](../../docs/object-audio.en.md) streams to **ADM BWF** or **DAMF**. Both formats share [`dekophony::atmos::MasterExporter`](include/dekophony/atmos_master_exporter.h) and a common Bed layout table. This module persists waveforms and spatial metadata only—it performs no decoding, JOC reconstruction, or loudspeaker/binaural rendering.

| Format | Default Bed | Optional Beds | Output files |
|---|---|---|---|
| ADM BWF | 5.1 (6 bed tracks) | 7.1, 7.1.2 | Single RF64 `.wav` with `axml`, `chna`, and `dbmd` |
| DAMF | 0.1 (1 bed track) | 5.1, 7.1, 7.1.2 | `.atmos`, `.atmos.audio`, and `.atmos.metadata` in one directory (open `.atmos`) |

Input is 48 kHz planar `float32`. Plane 0 carries LFE, followed by `ObjectAudioFrame::object_count` full-band object planes. The first accepted frame fixes the count for the master (0 to 118). Scene declarations and active object counts may vary. Frames from [Multichannel PCM Source](../multichannel_pcm/README.en.md) can be written directly.

Each object uses one physical track per distinct [binaural mode](../../docs/object-audio.en.md#per-object-binaural-modes) in the programme. Returning to a mode reuses its track. All copies share the original trajectory. Each sample goes to one track and the others receive zeros. Objects without commands retain one track each. The limits are 118 object tracks after splitting and 128 tracks including the Bed. Only LFE carries audio in the Bed. The other Bed tracks contain silence. With 15 JOC slots, the defaults yield 21 tracks for ADM BWF and 16 for DAMF.

> [!IMPORTANT]
> **Both ADM BWF and DAMF export fixed 48 kHz, 24-bit signed integer PCM**, matching [Dolby Atmos Music Delivery Playbook p. 7](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7).
>
> The exporter scans sample peaks across LFE and all objects over the entire programme. **Only when the maximum absolute sample exceeds 1.0 are all tracks attenuated uniformly to a −0.1 dBFS peak**, preserving relative track balance and dynamics; peaks at or below 1.0 remain unscaled. Samples are then [quantized to 24-bit](../../core/foundation/pcm24.h) via truncation toward zero without dither.

The temporary `float32` file stores LFE and all object planes in the output directory (11.52 MB per plane per minute). It is removed on completion, cancellation, or error. Peak protection covers discrete track samples only; inter-sample true peaks and rendered mix peaks must be checked separately.

## Command-line usage

After [building the CLI](../../README.en.md#build-and-run), export masters from E-AC-3 JOC inputs:

```text
dekophony input.m4a -o song.adm.wav
dekophony input.m4a --bed-layout 7.1.2 -o song.legacy.wav
dekophony input.m4a --damf -o song.atmos
dekophony input.m4a --damf --bed-layout 7.1 -o song.71.atmos
```

- Without `-o`, output writes to `output/<name>.adm.wav` or `output/<name>.atmos` beside the executable (DAMF paths missing `.atmos` append it automatically).
- `--damf`, `--speaker-layout`, and `--binaural` are mutually exclusive; `--bed-layout` applies to master export only (invalid values or misuse exit with code 2).
- `--bed PATH` supplies pre-decoded core PCM and does not pick the master Bed. `--keep-raw` saves pre-attenuation 16-channel little-endian interleaved `float32` PCM (LFE, objects 1–15).
- `--gain-db` acts before export; `--clip-action` applies only to direct rendered `int24` WAVs. The CLI reports input peak and attenuation whenever peak protection engages.

## Standalone build

Requires CMake 3.20+ and a C++20 compiler. No JOC Rebuilder, renderers, HRTF, or Dolby tools required. Run from the repository root:

```sh
cmake -S module/atmos_master_exporter -B build/atmos-standalone -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/atmos-standalone --config Release
ctest --test-dir build/atmos-standalone -C Release --output-on-failure
```

To embed target `atmos_master_exporter` in an external CMake project (matching the MSVC runtime library):

```cmake
add_subdirectory("${REPO}/module/atmos_master_exporter" atmos-build)
target_link_libraries(my_app PRIVATE atmos_master_exporter)
if(MSVC)
    set_property(TARGET my_app PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(my_app PRIVATE /utf-8)
endif()
```

## C++ export example

**Note:** Opening an ADM BWF target immediately creates or truncates the WAV file; aborting deletes the incomplete WAV without restoring any overwritten file.

```cpp
#include <span>
#include "dekophony/atmos_master_exporter.h"

dekophony::Status save_master(const std::string& path, dekophony::atmos::Format format,
                              std::span<const dekophony::audio::ObjectAudioFrame> frames) {
    dekophony::atmos::Options options;
    options.format = format;
    dekophony::atmos::MasterExporter writer;
    auto status = writer.open(path, options);
    if (!status.ok()) { return status; }
    for (const auto& frame : frames) {
        status = writer.write(frame);
        if (!status.ok()) { return status; }
    }
    return writer.finalize();
}
```

Set `options.bed_layout = "5.1"` before `open` for a 5.1 DAMF. After `finalize()` succeeds, `writer.stats()` reports `input_peak`, `output_peak`, and `attenuation_db` (0 when untriggered).

## C++20 object-frame interface

All symbols reside in `dekophony::atmos`. `write_view` accepts read-only object-frame views along the identical export path.

| `Options` field | Values and defaults |
|---|---|
| `format` | Default `Format::AdmBwf`; `Format::Damf` writes the three-file DAMF set. |
| `bed_layout` | Format default when omitted; explicit empty or unsupported names return `DEKOPHONY_ERR_LAYOUT_UNSUPPORTED`. |
| `binaural_mode` | Initial object mode and non-LFE Bed mode. Default `BinauralMode::Mid` (also `Off`, `Near`, `Far`, `Unspecified`). LFE is always `Off`. |
| `trajectory_mode` | Default `TrajectoryMode::Compact`; `Dense64` applies to ADM only (DAMF emits events independently). |
| `adm_trim` | Optional programme-level `ProgramTrim` for ADM (falls back to first trim within the first 64 frames; rejected for DAMF, which tracks per-object bypass flags). |

Operate one `MasterExporter` sequentially per master with UTF-8 paths:

1. `validation_errors(options)` validates without touching disk. `open(path, options)` copies options and populates `stats().bed_layout`. `stats().tracks` stays zero until the first successful write.
2. `write(frame)` borrows each 48 kHz frame synchronously (`pts_samples == stats().samples`, finite PCM, arbitrary frame lengths). Missing `metadata` retains prior state. An empty `Scene` with zero declarations is an explicit snapshot.
3. Call `finalize()` after writing at least one frame to apply global peak attenuation, quantize to 24-bit PCM, and publish output (`stats().transitions` counts ADM object blocks or DAMF object events, excluding Beds). `stats().tracks` counts Bed plus input slots while writing and physical tracks after finalization. A split exceeding the limit closes the session with `DEKOPHONY_ERR_INVALID_ARGUMENT` and reports the required object count.
4. Exceeding the object limit, changing the slot count mid-master, malformed frames and non-finite samples return `DEKOPHONY_ERR_INVALID_ARGUMENT`. Invalid lifecycle calls and empty finalization return `DEKOPHONY_ERR_STATE`. Both errors leave the frame unconsumed and the peak unchanged. I/O errors, post-audio finalize failures, `abort()`, and destruction clean up incomplete files.

Helper functions `damf_manifest_path(path)` and `is_damf_member(manifest, path)` normalize DAMF paths and detect collisions with companion files.

## Shared library C ABI v1

Link `dekophony_atmos_master` and include [`dekophony_atmos_master.h`](include/dekophony_atmos_master.h). Call `dekophony_atmos_master_config_init` (`format = 0` for ADM BWF, `1` for DAMF; `bed_layout = NULL` for format default), optionally inspect issues via `dekophony_atmos_master_validate`, then open with `dekophony_atmos_master_open(path, &config, &master)`.

Feed [C ABI v1 frames](../../docs/object-audio-abi.md) via `dekophony_atmos_master_write` (synchronous borrow), finish with `dekophony_atmos_master_finalize`, read `dekophony_atmos_master_get_stats` (copy `bed_layout` before further calls or destruction), and always release via `dekophony_atmos_master_destroy` (aborting unfinished exports). Copy `dekophony_atmos_master_last_error(&stage)` immediately on the same thread on error.

## C file tasks

The example uses [`dekophony_core.h`](../../include/dekophony_core.h) with file task configuration v6 and core ABI 8. Keep the UTF-8 paths valid until the call returns.

```c
#include "dekophony_core.h"

dekophony_error export_master(const char *input, const char *output, int damf,
                              const char *bed, dekophony_task_result *result) {
    dekophony_task_config cfg = {0};
    cfg.struct_size = sizeof cfg;
    cfg.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    cfg.input_path = input;
    cfg.output_path = output;
    cfg.operation = damf ? DEKOPHONY_OP_DAMF : DEKOPHONY_OP_ADM_BWF;
    cfg.bed_layout = bed;
    cfg.adm_binaural_mode = DEKOPHONY_BINAURAL_MID;
    return dekophony_task_execute(&cfg, NULL, result);
}
```

`bed_layout == NULL` selects the format default. With 15 JOC slots, set `bed_layout = "7.1.2"` for 25 tracks. To match the CLI default, set `adm_binaural_mode` to `DEKOPHONY_BINAURAL_MID`. Zero means `Off`. DAMF encodes Mid as `undefined` (Dolby Atmos Conversion Tool 2.1.2 rejects literal `mid`). `dekophony_task_result.output_samples` is per track, `output_format_actual` is `DEKOPHONY_FORMAT_PCM24`, and size/SHA-256 cover the main file (`.wav` for ADM, `.atmos` manifest for DAMF).

## Integration and verification

- [Track mapping, peak protection, and compatibility guide (Chinese)](docs/object-export.md) covers track indices, peak attenuation math, RF64/AXML/CHNA/DBMD, DAMF events, and measured tool compatibility (AtmosInfo 1.1, Dolby Atmos Conversion Tool 2.1.2).
- [Standalone tests](tests/test_master_export.cpp) verify all seven format/layout combinations, track order, peak protection, quantization, and metadata.
