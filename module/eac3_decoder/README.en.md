# E-AC-3 Decoder

[中文](README.md) · [Standalone build](#standalone-build) · [Minimal example](#minimal-example) · [Session contract](#decode-session-and-call-order) · [PCM frame format](#pcm-frame-format-and-channel-order) · [FFmpeg backend](#ffmpeg-cli-placeholder) · [Shared C library](#shared-library-session)

**No native E-AC-3 decoding algorithm is implemented yet.** The default placeholder implementation behind the [public `Decoder` interface](include/dekophony/eac3_decoder.h) wraps the FFmpeg command-line executable to decode core multichannel audio and returns decoded PCM frames in memory.

Inputs are a raw E-AC-3 elementary stream starting at sample 0, the total audio frame count, and the core channel layout. Output is 48 kHz interleaved `float32` PCM with 1536 samples per channel per frame. The syncframe reader can be used independently without invoking FFmpeg. JOC matrix parsing and object reconstruction live in [JOC Rebuilder](../joc_rebuilder/README.en.md).

## Standalone build

Requires CMake 3.20+ and a C++20 compiler. Running the default backend requires an `ffmpeg` executable with E-AC-3 support; alternatively, `make_pcm_reader` reads pre-decoded PCM directly. Run from the repository root:

```sh
cmake -S module/eac3_decoder -B build/decoder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/decoder --config Release --target eac3_decoder_tests
ctest --test-dir build/decoder -C Release -R "^decoder_" --output-on-failure
```

[Standalone tests](tests/test_decoder.cpp) cover both direct PCM reading and live FFmpeg invocation (registering only the former when FFmpeg is absent at configure time).

## Minimal example

Link the CMake target `eac3_decoder`. The example below reads a **4-frame 5.1** elementary stream matching the optional CTest fixture:

```cpp
#include "dekophony/eac3_decoder.h"

int main() {
    auto decoder = dekophony::decoder::make_default_decoder();
    if (!decoder->open({"decoder_fixture.eac3", dekophony::audio::CoreLayout::Surround51, 4}).ok()) {
        return 1;
    }
    dekophony::audio::CorePcmFrame frame;
    bool eof = false;
    for (;;) {
        if (!decoder->read(frame, eof).ok()) { return 2; }
        if (eof) { break; }
        if (!frame.valid()) { return 3; }  // Forward to Rebuilder
    }
    decoder->close();
}
```

## Elementary streams and syncframe grouping

The decoder and JOC Rebuilder consume the same elementary stream and pair core PCM with metadata by audio frame index. Independent and dependent substreams cover the same time interval, so multiple syncframes may belong to a single 1536-sample audio frame; see [Reconstruction session and call order](../joc_rebuilder/README.en.md#reconstruction-session-and-call-order).

The [syncframe reader](include/dekophony/eac3_reader.h) ([implementation](src/eac3_reader.cpp)) extracts AC-3 and E-AC-3 syncframes from a byte stream, parsing frame sizes, substream identifiers, and channel configurations starting from audio frame 0. Encountering a repeated `(codec, strmtyp, substreamid)` key ends the current group and starts the next audio frame. [File input](include/dekophony/eac3_file_input.h), trim probing, metadata reports, and `Rebuilder` all share this frame index.

`dekophony::eac3::FrameReader` operates independently of any PCM backend: append bytes with `push` and drain syncframes via `next` (`Ok` yields a frame, `End` means more bytes are needed, `Fail` reports diagnostics via `error()` and `error_message()`). Call `finish()` at EOF and drain remaining frames; trailing partial frames fail. `Frame::data` borrows internal reader storage and must be consumed before the next `push` or reader destruction.

## Decode session and call order

Each `dekophony::decoder::Decoder` instance is exclusively owned by its caller and processes one stream sequentially (safe to pass across threads between synchronized stages, never concurrently).

| Method | Contract on success |
|---|---|
| `check() const` | Verifies runtime dependencies (default succeeds) without decoding. |
| `open(const DecodeRequest&)` | Discards any prior session and starts at sample 0. Caller keeps the input file readable while open. |
| `read(CorePcmFrame&, bool& eof)` | Yields one complete frame per call. Frame data is valid only when `ok()` and `eof == false`. Repeated reads after EOF succeed with `eof == true`. |
| `close()` | Idempotent; releases session state and owned temporary files (also invoked by destructor). No seek—reopen to replay. |

`DecodeRequest` fields:

| Field | Meaning |
|---|---|
| `elementary_path` | UTF-8 path to the raw elementary stream (all substreams). Ignored by external PCM readers. |
| `layout` | Required output channel identity and order (e.g., from `Rebuilder::layout()`). |
| `frame_count` | Positive total audio frame count of the complete input. |
| `dynamic_range_scale` | Finite DRC scale factor; default 0 disables DRC. |
| `target_level` | Integer target loudness in dB; default 0 leaves it unspecified. |
| `frame_limit` | Optional prefix limit in audio frames; 0 decodes to EOF, non-zero caps at `min(frame_limit, frame_count)`. |

File frontends may include [`dekophony/eac3_file_input.h`](include/dekophony/eac3_file_input.h): `ElementaryFile::prepare()` passes raw streams through and extracts the first audio track from containers into a temporary file owned by the instance. `make_default_decoder()` creates the FFmpeg CLI backend, while `make_pcm_reader(path)` reads pre-decoded PCM without applying DRC or target level.

## PCM frame format and channel order

For audio frame $f \ge 0$, `audio::CorePcmFrame` owns `std::vector<float> interleaved` containing $1536 C$ samples at $48000\thinspace\mathrm{Hz}$ indexed by `n * C + c` ($0 \le n < 1536$, $0 \le c < C$), with `pts_samples = 1536 * f` relative to the start of the elementary stream (excluding container timestamps, reconstruction latency, and metadata offsets). Full-scale reference amplitude is 1.0 without user gain, `clipgain`, or clipping.

| `CoreLayout` | $C$ | Interleaved channel order (from index 0) | Full-band matrix carrier indices |
|---|---:|---|---|
| `Surround51` | 6 | L R C LFE Ls Rs | 0 1 2 4 5 |
| `Rear71` | 8 | L R C LFE Lrs Rrs Ls Rs | 0 1 2 6 7 4 5 |
| `Height512` | 8 | L R C LFE Ls Rs Vhl Vhr | 0 1 2 4 5 6 7 |
| `Top512` | 8 | L R C LFE Ls Rs Lts Rts | 0 1 2 4 5 6 7 |

Index 3 is always LFE; `Unknown` applies only prior to layout detection. The layout remains fixed for the session. Custom backends must reorder native channel layouts prior to returning frames and must not pre-compensate delay.

**Time origin and custom backends.** PTS 0 denotes the first untrimmed decoded sample. In raw-stream experiments, FFmpeg-decoded 5.1 and 7.1 front-left impulses lag the pre-encoded waveform by 256 samples, and JOC reconstruction adds 1217 samples, yielding the default 1473-sample metadata offset (see [JOC mathematics §11.2 and Appendix C](../joc_rebuilder/docs/joc-rebuilder-math.en.md)). Replacement decoders that trim initial padding must account for this offset in their adapter rather than shifting frame indices.

## FFmpeg CLI placeholder

The [file frontend](src/file_input.cpp) invokes FFmpeg via [process management](src/ffmpeg/process.cpp). CLI lookup checks `--ffmpeg PATH`, then environment variable `FFMPEG`, then `PATH`.

```text
ffmpeg -hide_banner -loglevel error -y -i INPUT -map 0:a:0 -vn -c:a copy -f eac3 STREAM
ffmpeg -hide_banner -loglevel error [-target_level LEVEL] -drc_scale SCALE -y -i STREAM -map 0:a:0 -vn [-ac 6] -ar 48000 -c:a pcm_f32le -f f32le PCM
```

The first command extracts track `0:a:0` for non-`.ec3`/`.eac3` container inputs (still required for containers with `--bed` or `--metadata-only`; raw streams with `--bed` or `--metadata-only` need no FFmpeg). The second runs during `open()`, passing `-target_level` only when non-zero and `-ac 6` only for 6-channel layouts (8-channel streams preserve native layout to avoid remapping height pairs to rear surrounds). The placeholder decodes the entire input to a headerless little-endian `float32` temporary file of exact size `frame_count * 1536 * C * 4` bytes under `--work-dir` and reads sequentially.

## Error handling and backend replacement

Check `dekophony::Status::ok()` on every call; inspect `code()`, `stage()`, and `message()` on failure (`DEKOPHONY_ERR_INVALID_ARGUMENT`, `DEKOPHONY_ERR_STATE`, `DEKOPHONY_ERR_LIBRARY_MISSING`, `DEKOPHONY_ERR_INPUT_NOT_FOUND`, `DEKOPHONY_ERR_INPUT_FORMAT`). Failed calls leave outputs invalid; close or reopen before retrying.

To plug in a custom decoder, subclass `Decoder`, implement `open`/`read`/`close` (and optionally `check`), and wire it into the [file-task factory](../../core/api/dekophony_task_api.cpp). See `test_injected_pcm_decoder` in [integration tests](../../tests/test_core.cpp) for a minimal in-memory backend example.

## Shared core PCM view

The [C struct](../../include/dekophony_core_pcm.h) and [C++ view](../../include/dekophony/core_pcm.h) share core PCM ABI v1 (48 kHz, 1536 samples/channel, 9216 or 12288 interleaved `float32` elements). `Decoder::read_view` borrows decoder storage directly for `Rebuilder::rebuild_view`, falling back to `read` by default. Cross-library callers exchange only C structs.

## Shared library session

Link `dekophony_eac3` and include [`dekophony_eac3.h`](include/dekophony_eac3.h) (`dekophony_eac3_*` functions, UTF-8 paths). Verify `dekophony_eac3_abi_version()` first; on non-zero return codes, copy `dekophony_eac3_last_error(&stage)` immediately on the same thread.

1. For demuxing or frame counting, call `input_create`, `input_check`, and `input_prepare` (and optionally `scan_create`/`scan_next`/`scan_destroy` to iterate syncframes; `data == NULL` on success indicates EOF).
2. Create a decoder with `create_ffmpeg` or `create_pcm`, then call `check` and `open` with the elementary path, layout, frame count, DRC scale, target level, and frame limit (0 = unlimited).
3. Loop `read`; consume the borrowed interleaved PCM (e.g., into `dekophony_joc_rebuild`) only when status is 0 and `eof == 0`, before the next `read`, `close`, `open`, or `destroy`.
4. Call `close` to reuse or `destroy` to release the decoder, followed by `input_destroy` (invalidating temporary files and borrowed paths).
