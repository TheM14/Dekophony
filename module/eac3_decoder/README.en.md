# E-AC-3 Decoder

[中文](README.md) · [Standalone build](#standalone-build) · [Minimal example](#minimal-example) · [Session contract](#decode-session-and-call-order) · [PCM frame format](#pcm-frame-format-and-channel-order) · [Native decoding](#native-decoding-and-container-input) · [Shared C library](#shared-library-session) · [Mathematics](docs/eac3-decoder-math.en.md) ([中文](docs/eac3-decoder-math.md))

The [default decoder](include/dekophony/eac3_decoder.h) decodes elementary streams in process, on demand, without external executables or temporary PCM. The [raw streaming API](include/dekophony/eac3_raw.h) supports variable sample rates and block counts.

Inputs are a raw E-AC-3 elementary stream starting at sample 0, the total audio frame count, and the core channel layout. Output is 48 kHz interleaved `float32` PCM with 1536 samples per channel per frame. The syncframe reader can be used independently without invoking FFmpeg. JOC matrix parsing and object reconstruction live in [JOC Rebuilder](../joc_rebuilder/README.en.md).

## Standalone build

Requires CMake 3.20+ and a C++20 compiler. Run these commands from the repository root.

```sh
cmake -S module/eac3_decoder -B build/decoder -DCMAKE_BUILD_TYPE=Release -DDEKOPHONY_BUILD_TESTS=ON
cmake --build build/decoder --config Release
ctest --test-dir build/decoder -C Release --output-on-failure
```

The [file frontend](src/file_input.cpp) uses the [demuxer](src/eac3_demux.cpp) to select a track and read packets from [MP4](src/mp4_demux.cpp), [Matroska](src/matroska_demux.cpp) or [MPEG-TS](src/mpeg_ts_demux.cpp). The [streaming decoder](src/eac3_raw.cpp) processes the elementary stream through [frame parsing](src/eac3_parser.cpp), [bit allocation and dequantization](src/eac3_quantization.cpp), [inverse transforms](src/eac3_transform.cpp) and [PCM synthesis](src/eac3_render.cpp).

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

The [syncframe reader](include/dekophony/eac3_reader.h) ([implementation](src/eac3_reader.cpp)) extracts AC-3 and E-AC-3 syncframes from a byte stream, parsing frame sizes, substream identifiers, and channel configurations starting from audio frame 0. Independent substream 0 (including an AC-3 core) starts a new group. [File input](include/dekophony/eac3_file_input.h), trim probing, metadata reports, and `Rebuilder` all share this frame index.

`dekophony::eac3::FrameReader` operates independently of any PCM backend: append bytes with `push` and drain syncframes via `next` (`Ok` yields a frame, `End` means more bytes are needed, `Fail` reports diagnostics via `error()` and `error_message()`). Call `finish()` at EOF and drain remaining frames; trailing partial frames fail. `Frame::data` borrows internal reader storage and must be consumed before the next `push` or reader destruction.

## Decode session and call order

Each `dekophony::decoder::Decoder` instance is exclusively owned by its caller and processes one stream sequentially (safe to pass across threads between synchronized stages, never concurrently).

| Method | Contract on success |
|---|---|
| `check() const` | The native decoder returns success. Custom backends can check prerequisites here without decoding. |
| `open(const DecodeRequest&)` | Discards any prior session and starts at sample 0. Caller keeps the input file readable while open. |
| `read(CorePcmFrame&, bool& eof)` | Yields one complete frame per call. Frame data is valid only when `ok()` and `eof == false`. Repeated reads after EOF succeed with `eof == true`. |
| `close()` | Closes the input file and releases decoder state. Repeated calls are safe. Reopen to replay from the start. |

`DecodeRequest` fields:

| Field | Meaning |
|---|---|
| `elementary_path` | UTF-8 path to the raw elementary stream (all substreams). Ignored by external PCM readers. |
| `layout` | Required output channel identity and order (e.g., from `Rebuilder::layout()`). |
| `frame_count` | Positive total audio frame count of the complete input. |
| `dynamic_range_scale` | DRC scale from 0 to 1. The default 0 disables DRC. |
| `target_level` | Integer dialogue target from −31 to −1 dBFS. The default 0 disables adjustment. |
| `frame_limit` | Optional prefix limit in audio frames; 0 decodes to EOF, non-zero caps at `min(frame_limit, frame_count)`. |

File frontends may include [`dekophony/eac3_file_input.h`](include/dekophony/eac3_file_input.h). `ElementaryFile::prepare()` passes standard raw streams through and extracts the selected E-AC-3 track into a temporary file owned by the instance. `make_default_decoder()` creates the native backend, while `make_pcm_reader(path)` reads pre-decoded PCM without applying DRC or target level.

## PCM frame format and channel order

For audio frame $f \ge 0$, `audio::CorePcmFrame` owns `std::vector<float> interleaved` containing $1536 C$ samples at $48000\thinspace\mathrm{Hz}$ indexed by `n * C + c` ($0 \le n < 1536$, $0 \le c < C$), with `pts_samples = 1536 * f` relative to the start of the elementary stream (excluding container timestamps, reconstruction latency, and metadata offsets). Full-scale reference amplitude is 1.0 without user gain, `clipgain`, or clipping.

| `CoreLayout` | $C$ | Interleaved channel order (from index 0) | Full-band matrix carrier indices |
|---|---:|---|---|
| `Surround51` | 6 | L R C LFE Ls Rs | 0 1 2 4 5 |
| `Rear71` | 8 | L R C LFE Lrs Rrs Ls Rs | 0 1 2 6 7 4 5 |
| `Height512` | 8 | L R C LFE Ls Rs Vhl Vhr | 0 1 2 4 5 6 7 |
| `Top512` | 8 | L R C LFE Ls Rs Lts Rts | 0 1 2 4 5 6 7 |

Index 3 is always LFE; `Unknown` applies only prior to layout detection. The layout remains fixed for the session. Custom backends must reorder native channel layouts prior to returning frames and must not pre-compensate delay.

**Time origin and custom backends.** PTS 0 denotes the first untrimmed decoded sample. In the 5.1 and 7.1 [impulse measurements](../joc_rebuilder/docs/joc-rebuilder-math.en.md#appendix-c-segmented-verification-of-core-pcm-and-reconstruction-delays), the decoded front-left peak occurs 256 samples after the original impulse. JOC reconstruction adds 1217 samples, giving the default metadata offset of 1473 samples. If a replacement decoder trims initial padding, compensate in the adapter and preserve the frame indices.

## Native decoding and container input

[RawDecoder](include/dekophony/eac3_raw.h) accepts arbitrary compressed chunks. Call `push(bytes)` and drain `next(pcm)` until `NeedInput`. At end of stream call `finish()` and drain until `End`. On `Error`, inspect `status()`. A partial final frame is an error. Call `reset(sample_anchor)` to discard all histories and queued data while retaining options.

Each `Frame` returns one time slice, from independent substream 0 to the next (or clean end of input). A slice advances by 256 times the block count (1, 2, 3 or 6), once across all substreams. Choose a program with `RawOptions::program`. Dependent channels replace matching positions or extend the layout. `RawPcm` holds interleaved doubles, speaker labels, actual rate, sample time and concealment status. Each selected syncframe records its byte offset, CRC result, gains, control words and bit offsets relative to the syncword. Retain the original compressed bytes to use these addbsi, skip and aux ranges.

- **Recovery.** On a CRC or syntax failure the decoder continues the previous overlap with zero spectra for the damaged syncframe and records `streams[i].error`. After sync loss it resumes at a verified program start. Supply a new anchor after a gap of known duration. Late, overlapping or unprimed transient repairs are skipped with a warning.
- **Profiles.** The default is ETSI TS 102 366 V1.4.1 (48, 44.1 and 32 kHz). Enhanced coupling uses amplitude distribution and skips 9(K−1) reserved bits per subsequent participating channel when signalled. Select `Standard::Atsc2018` to read K angle and chaos pairs and use complex phase projection across three blocks. Frame boundaries can require one additional slice of lookahead. Missing neighbours contribute zero. At unity gain and zero angle this model projects to half the shared spectrum. ATSC half rates use experimental half-band hearing thresholds and halved explicit decay values.
- **Levels.** The raw API defaults to a −31 dBFS dialogue target. The file adapter retains its default of 0 (bypass). Normal compression scales signed dynamic words from 0 to 1, with ties rounded to even. The default is off. Heavy mode uses compr when present and otherwise falls back to ordinary DRC. Core output uses the independent control words. Full extended output uses the final associated dependent stream for DRC across the program. Each block carries its own gain into overlap-add. Optional clipping follows overlap-add and defaults to off.
- **Numerics.** Integer bit allocation, double-precision AHT, FFT-based long and paired short transforms, a 257-term KBD window, complementary Hann transient fades and deterministic 64-bit LCGs per program, substream, position and purpose. Uniform dither is scaled by 1/√2. SPX uses unit-variance noise. Output is discrete at the original sample rate.

The file adapter primes one frame during `open` and reads incrementally. It accepts only six-block 48 kHz slices matching the requested speaker positions. A 5.1 request selects the independent core. Full reads check the total count, prefix reads validate only consumed frames. Use the raw API for concealment diagnostics. The shared library retains ABI 1 and adds `create_default`. The legacy `create_ffmpeg` and `make_ffmpeg_decoder` factories now create native sessions and ignore both path arguments.

### Track selection and timing

The [file frontend](src/file_input.cpp) identifies inputs by content. Standard raw streams keep their original path. For containers and word-swapped raw streams, the decoder, JOC and metadata readers share one temporary compressed stream in a private directory. Destroying the input removes the file. The optional `--bed` file is headerless little-endian float32 and may contain a complete frame prefix for a duration-limited job. The legacy `--ffmpeg` option and executable arguments are ignored.

| Input | Native ID | Packets and timing |
|---|---|---|
| MP4/M4A, fragmented MP4 | `track_ID` | Read `ec-3` samples from tables or fragment indexes. Preserve `dec3`, track timescale and edit offset. Separate media segments need a matching `--init-segment` |
| MKV/MKA | `TrackNumber` | Read `A_EAC3`, unpack Xiph, fixed and EBML laces and restore stripped headers. Timestamps use nanoseconds after CodecDelay |
| TS, M2TS | Program and PID | Read 188-, 192- and 204-byte packets with PAT/PMT and ATSC, DVB or HDMV signalling. Preserve source ranges per PES and unwrap 90 kHz timestamps |

For non-fragmented MP4/M4A, the sample count must agree with the chunk map and the decode durations in `stts`. The optional `ctts` table supplies composition offsets only for existing samples. The reader preserves these offsets, uses `PTS = DTS` for uncovered samples, skips zero-count entries and ignores surplus offsets. Truncated entries and samples outside `mdat` still fail the read.

Use `--program` to restrict TS program selection and `--audio-track` for the decimal native ID. An explicit selection must identify readable, clear E-AC-3. Automatic selection prefers a matching `--audio-language` tag, then enabled and default tracks. Pass [`dekophony_input_selection`](../../include/dekophony_input.h) to `dekophony_eac3_input_create_selected` or `dekophony_task_execute_with_input`. Zero initialization selects automatically.

The [C++ packet API](include/dekophony/eac3_demux.h) accepts files, memory and seekable short-read callbacks. The sink may take ownership of the bytes. `Report` contains tracks, selected index, audio frame count and coded samples per channel. Commit output on successful completion. Feed successive payloads to one `RawDecoder` and call `finish()` at end of input. A PES timestamp anchors the first new access unit starting in that packet, which may begin with the tail of the previous frame.

File tasks keep whole frames starting at coded sample zero. Packet consumers can use presentation timestamps, shorter final durations and DiscardPadding. Encrypted or scrambled content, external media references, complex edits, playlists and joining discontinuous streams are unsupported. Detected gaps and incompatible program changes fail the read.

## Error handling and backend replacement

Check `dekophony::Status::ok()` on every call. On failure, inspect `code()`, `stage()`, and `message()`. Invalid arguments return `DEKOPHONY_ERR_INVALID_ARGUMENT`, reading before opening a session returns `DEKOPHONY_ERR_STATE`, and a missing input file returns `DEKOPHONY_ERR_INPUT_NOT_FOUND`. An incomplete final syncframe raises `DEKOPHONY_ERR_BITSTREAM_TRUNCATED`. A frame count or channel layout that differs from the request raises `DEKOPHONY_ERR_INPUT_FORMAT`. Discard the output of a failed read and reopen the input before retrying.

To plug in a custom decoder, subclass `Decoder`, implement `open`/`read`/`close` (and optionally `check`), and wire it into the [file-task factory](../../core/api/dekophony_task_api.cpp). See `test_injected_pcm_decoder` in [integration tests](../../tests/test_core.cpp) for a minimal in-memory backend example.

## Shared core PCM view

The [C struct](../../include/dekophony_core_pcm.h) and [C++ view](../../include/dekophony/core_pcm.h) share core PCM ABI v1 (48 kHz, 1536 samples/channel, 9216 or 12288 interleaved `float32` elements). `Decoder::read_view` borrows decoder storage directly for `Rebuilder::rebuild_view`, falling back to `read` by default. Cross-library callers exchange only C structs.

## Shared library session

Link `dekophony_eac3` and include [`dekophony_eac3.h`](include/dekophony_eac3.h) (`dekophony_eac3_*` functions, UTF-8 paths). Verify `dekophony_eac3_abi_version()` first; on non-zero return codes, copy `dekophony_eac3_last_error(&stage)` immediately on the same thread.

1. For demuxing or frame counting, call `input_create`, `input_check`, and `input_prepare` (and optionally `scan_create`/`scan_next`/`scan_destroy` to iterate syncframes; `data == NULL` on success indicates EOF).
2. Create a decoder with `create_default` or `create_pcm`, then call `check` and `open` with the elementary path, layout, frame count, DRC scale, target level, and frame limit (0 = unlimited).
3. Loop `read`; consume the borrowed interleaved PCM (e.g., into `dekophony_joc_rebuild`) only when status is 0 and `eof == 0`, before the next `read`, `close`, `open`, or `destroy`.
4. Call `close` to reuse or `destroy` to release the decoder, followed by `input_destroy` (invalidating temporary files and borrowed paths).
