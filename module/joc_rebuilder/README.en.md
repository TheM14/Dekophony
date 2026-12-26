# JOC Rebuilder

[中文](README.md) · [Standalone build](#standalone-build) · [C++ interface](#reconstruction-session-and-call-order) · [Streaming loop](#continuous-streaming-example) · [Shared C library](#shared-library-and-output-buffers) · [Mathematics](docs/joc-rebuilder-math.en.md) ([中文](docs/joc-rebuilder-math.md))

JOC Rebuilder reconstructs [`ObjectAudioFrame`](../../docs/object-audio.en.md) instances from aligned core multichannel PCM and E-AC-3 JOC bitstream metadata. Output is 48 kHz planar `float32` PCM with 1536 samples per plane: plane 0 holds LFE, followed by 15 persistent full-band object slots (undeclared or inactive slots remain allocated).

The `joc_rebuilder` static library bundles the [syncframe reader](../eac3_decoder/include/dekophony/eac3_reader.h) alongside standalone [EMDF](../emdf/README.en.md) and [OAMD](../oamd/README.en.md) parsers. [Bitstream sources](src/bitstream/) handle EMDF container selection, ID14 matrices and Huffman tables, layout mapping, and cross-layer consistency checks. Callers supplying PCM directly need no decoder backend, renderer, exporter, or HRTF resources.

## Standalone build

Requires CMake 3.20+, a C++20 compiler with `std::barrier`, and thread support. Run from the repository root:

```sh
cmake -S module/joc_rebuilder -B build/rebuilder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/rebuilder --config Release --target joc_rebuilder_tests
ctest --test-dir build/rebuilder -C Release -R "^rebuilder$" --output-on-failure
```

[Standalone tests](tests/test_rebuilder.cpp) exercise the full pipeline on synthetic inputs.

## Minimal example

Link CMake target `joc_rebuilder`. The snippet below reconstructs **one complete audio frame** (all substreams) paired with its interleaved core PCM. For multi-frame streams, reuse one `Rebuilder` instance and call `finish_metadata()` only at EOF:

```cpp
#include "dekophony/rebuilder.h"

bool rebuild_one(std::span<const std::uint8_t> bytes,
                 const dekophony::audio::CorePcmFrame& pcm,
                 dekophony::audio::ObjectAudioFrame& out) {
    dekophony::rebuild::Rebuilder r;
    return r.open().ok() && r.push_metadata(bytes).ok() &&
           r.finish_metadata().ok() && r.ready() &&
           r.rebuild(pcm, out).ok() && out.valid();
}
```

## Inputs and outputs

[`dekophony::rebuild::Rebuilder`](include/dekophony/rebuilder.h) consumes two time-aligned inputs:

- **Bitstream**: raw E-AC-3 syncframe bytes in stream order (preserving independent, dependent, and any AC-3 core substreams). The rebuilder pairs ID14 (reconstruction matrices) and ID11 (OAMD scenes) inside [EMDF](../emdf/README.en.md) containers; selected ID11 payloads must parse cleanly via [OAMD Parser](../oamd/README.en.md). Submit complete syncframes, not MP4 containers or bare ID14 fields.
- **Core PCM**: matching [`audio::CorePcmFrame`](../eac3_decoder/README.en.md#pcm-frame-format-and-channel-order) from any decoder or memory source (rendered speaker mixes cannot substitute for core PCM).

Each successful `rebuild` emits an `audio::ObjectAudioFrame` preserving the input PCM's `pts_samples`. Internal filtering introduces the natural reconstruction delay—callers must not shift PCM manually. Groups lacking a paired JOC container emit empty `metadata`; ambiguous multi-container syncframes fail (see [Container selection, frame status, and recovery](#container-selection-frame-status-and-recovery)). `rebuild_view` borrows a [read-only core PCM view](../eac3_decoder/README.en.md#shared-core-pcm-view) along the identical validation and DSP path.

## Reconstruction session and call order

1. `open(const Options& = {})` initializes fresh session state, clearing queued bytes, pending groups, filter histories, sequence tracking, and statistics. Instances are non-copyable and must not be used concurrently; reopen after failure.
2. `push_metadata(std::span<const std::uint8_t>)` accepts arbitrary byte chunks and copies needed data before returning. Independent substream 0 (including an AC-3 core) starts a new group. Dependent ids belong to their preceding parent.
3. `layout()` returns `CoreLayout::Unknown` until the first complete valid JOC group arrives; wait for a known layout before opening a file decoder. Truncated initial ID14 payloads cannot lock layout; mid-stream layout changes or contradictory channel counts fail.
4. While `ready()` is true, pass the **next** PCM frame to `rebuild(const CorePcmFrame&, ObjectAudioFrame&)`, which verifies 48 kHz, layout, size, and `pts_samples == stats().frames * 1536`. Invalid PCM fails without advancing the queue or DSP history, allowing retry with corrected PCM.
5. Call `finish_metadata()` at EOF to enqueue the final group, then drain until `!ready()`. Idempotent; no further bytes may be pushed afterward. Produces zero extra frames on empty input and returns `DEKOPHONY_ERR_EMDF_TRANSPORT` if groups existed without any complete JOC payload.
6. Parse, cross-layer, or kernel errors require checking `Status` and calling `open()` again. Calling `rebuild` before `open` or when `!ready()` returns `DEKOPHONY_ERR_STATE`.

Interleave metadata pushes with `rebuild` calls on long programmes to bound queued metadata memory.

| `Options` field | Default | Description |
|---|---:|---|
| `gain_db` | 0 | Output amplitude gain in dB (finite, within $[-200, 200]$ dB). |
| `native_threads` | 0 | Total JOC reconstruction threads including the calling thread. 0 or 1 runs single-threaded on the caller; values above 15 cap at 15. |
| `object_delay_samples` | 1473 | Metadata timing offset forwarded to consumers (samples). C++ allows explicit 0; legacy file-task config 0 selects the default. |
| `frame_limit` | 0 | 0 = unlimited; non-zero caps output frames from the start (corrupted leading frames still scan forward for a valid layout). |
| `lock_initial_phase` | false | False updates surround phase shift per valid ID14 (matching C streams); file tasks set true to lock the first valid configuration. |

Omitting `--native-threads` on the CLI runs single-threaded; explicit positive values such as `--native-threads 4` run the caller plus 3 workers for JOC reconstruction only.

`stats()` returns a read-only reference invalidated on reopen or destruction (`frames`, `last_object_count`, `last_clipgain` update on successful output; diagnostic counters update during parsing).

## Container selection, frame status, and recovery

[ETSI TS 102 366, Annex H.1](https://www.etsi.org/deliver/etsi_ts/102300_102399/102366/01.04.01_60/ts_102366v010401p.pdf#page=203) lists `auxdata` and audio block `skipfld` fields as possible EMDF carriers. When the sync word starts a skip field and the container exceeds that field, the [audio block parser](../eac3_decoder/include/dekophony/eac3_reader.h) verifies the boundaries. The Rebuilder joins subsequent skip fields in block order within the same syncframe. For example, a 526-byte container may occupy fields of 511 and 15 bytes. Reading straight through the gap can misinterpret audio bits as matrix parameters even when syntax checks pass. Reconstruction, metadata inspection and C payload extraction therefore use the same fragment handling.

[EMDF scanning](src/bitstream/joc_container.cpp) retains top-level containers in each syncframe carrying both ID11 and ID14, ordered by starting bit. A sole candidate passes directly to parsing; multiple candidates score as follows:

1. ID14 parse failure or frame status 2, 4, or 7 scores 0.
2. Other parseable candidates score 1, plus 1 if both ID11 and ID14 carry matching explicit group IDs.
3. A unique strictly positive maximum wins (others count as extra-container diagnostics); ties or zero-max return `DEKOPHONY_ERR_EMDF_TRANSPORT`.

Distinguish `dekophony_error` ([`dekophony_core.h`](../../include/dekophony_core.h)), `dekophony_frame_params::status`, and the [internal 5-state machine](docs/joc-rebuilder-math.en.md#102-five-state-sequence-machine). `status` values:

| Value | Parse outcome and handling |
|---|---|
| 0 | ID14 passed validation (still subject to cross-layer checks before locking layout). |
| 2 | `joc_dmx_config_idx` outside 0–4 (`DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT` in container parsing). |
| 3 | More than 15 object slots declared (including 16). |
| 4 | Unknown parameter-band index. |
| 5 | Step slot offset outside 0–23 or not strictly increasing. |
| 6 | Excess full bytes after byte alignment. |
| 7 | Complete 30-bit fixed header (`joc_header`, `clipgain`, sequence counter) followed by premature EOF; only decoded fields are trusted. |

An incomplete 30-bit fixed header returns `DEKOPHONY_ERR_BITSTREAM_TRUNCATED`. Status 7 increments `truncated_joc_frames` and continues via Section 10 recovery (standalone `dekophony_check_id14_padding` reports truncation). Statuses 3–7 never replace matrix targets. [Cross-layer checks](src/bitstream/joc_parser.cpp) reject unmappable extension configs or carrier-dimension contradictions while logging `chanmap` mismatches and `bed_mask_mismatch_frames`.

## Continuous streaming example

```cpp
#include "dekophony/eac3_decoder.h"
#include "dekophony/rebuilder.h"
#include <fstream>

bool run(const std::string& path, std::uint64_t frames, dekophony::decoder::Decoder& decoder) {
    std::ifstream input(path, std::ios::binary);  // ASCII path in this example
    dekophony::rebuild::Rebuilder r;
    if (!input || !r.open().ok()) { return false; }
    struct Guard {
        dekophony::decoder::Decoder& d;
        ~Guard() { d.close(); }
    } guard{decoder};
    std::uint8_t bytes[16384];
    dekophony::audio::CorePcmFrame pcm;
    dekophony::audio::ObjectAudioFrame objects;
    bool opened = false;
    for (;;) {
        input.read(reinterpret_cast<char*>(bytes), sizeof(bytes));
        if (input.bad()) { return false; }
        const auto n = static_cast<std::size_t>(input.gcount());
        if (!(n ? r.push_metadata({bytes, n}) : r.finish_metadata()).ok()) { return false; }
        if (!opened && r.ready()) {
            if (!decoder.open({path, r.layout(), frames}).ok()) { return false; }
            opened = true;
        }
        while (r.ready()) {
            bool eof = false;
            if (!decoder.read(pcm, eof).ok() || eof ||
                !r.rebuild(pcm, objects).ok() || !objects.valid()) { return false; }
            // Consume or move `objects` before the next rebuild overwrites it.
        }
        if (!n) { break; }
    }
    return opened && r.stats().frames == frames;
}
```

## File tasks, bitstream validation, and streaming

- **File tasks**: [CLI](../../core/cli/dekophony.cpp) and [task API](../../core/api/dekophony_task_api.cpp) drive [`task.cpp`](../../core/task/task.cpp), passing full `ObjectAudioFrame` buffers to speaker rendering, Rosella, or master export.
- **Metadata inspection**: [`metadata_inspection.h`](include/dekophony/metadata_inspection.h) is independent of reconstruction sessions. For compatibility, `inspect_metadata` and `--metadata-only` use the single-block, 16-slot OAMD view (multi-block frames fail there even though `Rebuilder` supports them). `probe_trim` and reconstruction use the full multi-block view; `describe_bed` reports Bed layout name and non-LFE channel count.
- **Bitstream validation**: [`dekophony_core.h`](../../include/dekophony_core.h) exposes three [bitstream checks](include/dekophony/bitstream_api.h) for ID14 parsing, single-syncframe inspection, and padding verification.
- **C streaming**: [`dekophony_stream.h`](../../include/dekophony_stream.h) pairs `DEKOPHONY_STREAM_IN_EAC3` with `DEKOPHONY_STREAM_IN_CORE_PCM` (channel count 0 defaults to 6, sample rate 0 defaults to 48 kHz; mismatched totals at EOF fail). Use `DEKOPHONY_STREAM_OUT_OBJECT_FRAME` for full scenes or `DEKOPHONY_STREAM_OUT_PCM_OBJECTS16` for audio-only 16-plane frames.

## Shared library and output buffers

Link `dekophony_joc` directly without `dekophony_core` via [`dekophony_joc.h`](include/dekophony_joc.h) (JOC ABI v1). Check `dekophony_joc_abi_version()` first. Create one session per stream and one output buffer per in-flight frame (a single buffer suffices for synchronous single-threaded consumption).

1. Create a default session with `dekophony_joc_create(0.0, 0, 1473, 0, 0, &session)` (gain dB, threads, object delay samples, frame limit, lock-initial-phase flag; pass `1` for the last flag to match legacy file tasks).
2. Push raw elementary bytes via `dekophony_joc_push_metadata` and close metadata with `dekophony_joc_finish_metadata`. `dekophony_joc_layout` returns 0 until determined; whenever `dekophony_joc_ready` is true, rebuild the next [core PCM frame](../../include/dekophony_core_pcm.h).
3. Allocate an output buffer with `dekophony_joc_output_create(&buffer)` and consume synchronously before reusing the buffer:

```c
#include "dekophony_joc.h"

int32_t rebuild_one(dekophony_joc_rebuilder* session, const dekophony_core_pcm_frame* pcm,
                    dekophony_joc_output* buffer, dekophony_object_frame_callback consume,
                    void* context) {
    int32_t code = dekophony_joc_rebuild(session, pcm, buffer);
    if (code != DEKOPHONY_OK) return code;
    return consume(context, dekophony_joc_output_frame(buffer));
}
```

4. `dekophony_joc_output_frame` lends the full frame (plane 0 = LFE, planes 1–15 = objects); reusing or destroying the buffer invalidates prior pointers, while rebuilding into a separate buffer leaves earlier frames untouched.
5. Query statistics via `dekophony_joc_get_stats`, copy `dekophony_joc_last_error(&stage)` immediately on error, and destroy buffers and sessions with `dekophony_joc_output_destroy` and `dekophony_joc_destroy`. Diagnostic helpers (`inspect`, `probe_trim`, `describe_bed`) also ship in `dekophony_joc`; legacy `ejoc_renderer_*` remains exported by `dekophony_core`.

## Implementation and derivation

- [Section 12 of the E-AC-3 decoding model](../eac3_decoder/docs/eac3-decoder-math.en.md#12-discrete-channel-output-and-the-joc-time-base) explains the core PCM channel order and how sample indices align each frame with its JOC payload.
- [Reconstruction kernel](src/reconstruction_kernel.cpp) receives matrices and PCM through the [frame adapter](src/kernel_adapter.cpp).
- [Mathematical model](docs/joc-rebuilder-math.en.md) derives `clipgain`, QMF analysis, phase compensation, parameter-band expansion, interpolation, synthesis, error recovery, and delay measurements end to end.
