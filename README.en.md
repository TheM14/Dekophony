# JustOneCacophony — C++ Core

[中文](README.md) · [Mathematics](docs/math.en.md) · [Dolby Atmos Master Exporter](module/atmos_master_exporter/README.md) · [Rosella Binaural Renderer](module/rosella_binaural_renderer/docs/binaural.en.md) · [SIMD dispatch](module/rosella_binaural_renderer/docs/simd.en.md)

The C++ implementation of JustOneCacophony: an execution core for E-AC-3 JOC
bitstream parsing, object reconstruction and rendering. It extracts EMDF, ID14 JOC
parameters and ID11 OAMD metadata from E-AC-3 syncframes, combines them with the
core 5.1 or 7.1 PCM decoded by FFmpeg to rebuild the LFE and 15 object signals, and writes
ADM BWF, DAMF, a WAV for a chosen speaker layout, or a binaural WAV using Rosella
with a user-supplied `.personalized_headphone` model.

This is research code, not a complete, standard-conformant or production JOC
decoder. It covers the bitstream forms it implements and reports an explicit error
on unknown variants instead of pretending everything is in harmony.

## Building

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Only MSVC (VS 2022, static CRT) is validated locally; Linux and macOS are built and
unit-tested by `.github/workflows/ci.yml`. Floating-point behaviour is part of the
byte-exact acceptance, so fast-math is never enabled: `/fp:precise` on MSVC,
`-fno-fast-math` elsewhere.

The heaviest binaural loops are **runtime-dispatched**: one binary carries several
ISA variants and picks the widest one at startup from CPUID/XGETBV, with the output
byte-identical either way (see [SIMD dispatch](module/rosella_binaural_renderer/docs/simd.en.md)). `JOC_ENABLE_AVX2` /
`JOC_ENABLE_AVX512` are both ON by default. To build only the baseline kernels, run

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DJOC_ENABLE_AVX2=OFF -DJOC_ENABLE_AVX512=OFF
```

The resulting binary runs on x86-64 CPUs with baseline SSE2 support.

### Paths and encoding

Every path inside the library is **UTF-8**, converted only at the OS boundary
(`core/foundation/fs_utf8.*`): on Windows through `std::filesystem::path` (UTF-16
inside) into `_wfopen`/`CreateProcessW`, and as plain bytes elsewhere. Command line
arguments are re-parsed from `GetCommandLineW` + `CommandLineToArgvW` on Windows and
the console code page is set to UTF-8, so non-ASCII paths (Japanese, Chinese, ...)
work for the input, the ffmpeg child process and the output files alike; a
non-ASCII path regression case runs in `ctest`.

## Artifacts

| Artifact | Purpose |
|---|---|
| `joc_core.dll` | The engine: bitstream parsing, JOC/OAMD, DSP, speaker and binaural rendering, ADM BWF, DAMF and WAV writing, file task, streaming surface |
| `joc_cli.exe` | Command line frontend for file tasks |
| `include/joc_core.h` | Engine, telemetry and file-task interface (pure C) |
| `include/joc_stream.h` | Embedder-facing streaming push/pull interface (pure C, self-contained) |

## Command line

Pass the input as a positional argument. **ADM BWF defaults to a 5.1 bed** (21 tracks).
`--damf` defaults to an LFE-only 0.1 bed (16 tracks). Both formats accept `--bed-layout`
with 5.1, 7.1 or 7.1.2. Use `--speaker-layout` or `--binaural` to render a WAV directly.
Without `-o`, files go to `output/` beside the executable. See the [export guide](module/atmos_master_exporter/docs/object-export.md)
for channel order and compatibility tests.

**The exporter always writes ADM BWF and DAMF as 48 kHz, 24-bit integer PCM.**
The exporter scans the LFE and all objects over the entire programme. If any sample
exceeds 1 in absolute value, it attenuates all tracks equally to bring the peak to
**−0.1 dBFS**. Otherwise, it leaves levels unchanged. It then quantizes to 24 bits
by truncating toward zero without dither. The CLI and JSON report show any attenuation in dB.

Allow about 184 MB per minute of temporary space in the output directory.
Use `--keep-raw` to save a separate copy of the `float32` audio before attenuation.
`--clip-action` applies only to directly rendered WAV files.

```powershell
# Export ADM BWF by default
joc_cli input.m4a
#   -> output/input.adm.wav

joc_cli input.m4a --bed-layout 7.1.2 -o out/adm.wav  # original 25 tracks
joc_cli input.m4a --damf                             # output/input.atmos and two sidecars
joc_cli input.m4a --damf --bed-layout 5.1 -o out/mix.atmos

# Speaker layout
joc_cli input.m4a --speaker-layout 5.1           # -> output/<name>.5.1.wav
joc_cli input.m4a --speaker-layout 7.1.4 --speaker-output out/714.wav --speaker-format int24

# Binaural (defaults to <exe>/HRTF/binaural.personalized_headphone)
joc_cli input.m4a --binaural
joc_cli input.m4a --binaural --personalized-headphone HRTF/listener.personalized_headphone
#   -> output/<name>.binaural.wav
joc_cli input.m4a --binaural --personalized-headphone --rosella-filterbank 2   # captured bank

# Other common switches
joc_cli input.m4a --duration 30 --gain-db -3 --trajectory-mode dense64
joc_cli input.eac3 --metadata-only --print-metadata summary   # parse and print metadata only
```

`--speaker-format` / `--binaural-format` default to `float32`; an `int24` request that
would clip follows `--clip-action` (default `ask`; a non-interactive terminal must
pass `continue`, `float32` or `abort`). `--duration` is in **seconds**, and
`--object-delay-samples`, `--speaker-metadata-offset`, `--binaural-tail-seconds` and
`--binaural-tail-threshold` (1e-8, the binaural tail trim) keep the reference
defaults. A run always writes `<output>.report.json` (`--report-json` overrides it).

`--rosella-filterbank 1|2` picks the filterbank of the Rosella `.personalized_headphone`
path: `1` (default) is the public 13-tap / 6-slot bank, `2` is the captured 11-tap /
3-slot bank. Their latencies are 961 and 448 samples, and each keeps its own
coefficients, history and flush capacity. See
[Rosella filterbank](module/rosella_binaural_renderer/docs/rosella_filterbank.en.md).

**Differences from the reference:** `--backend python` and the metadata sidecars
(`--metadata-dir`, `--metadata-cache`, `--metadata-backend sidecar`) are unavailable
in this build and fail immediately with an explanation instead of being ignored.
This build adds `--bed` (pre-decoded
6- or 8-channel interleaved float32 PCM, which skips ffmpeg decoding), `--work-dir`,
`--report-json`, `--dry-run`, `--quiet` and `--rosella-filterbank`.

## Speaker layouts and channel order

`--speaker-layout` accepts the twelve layouts below, and the PCM/WAV channel order is the order in
the table:

| Layout | Channel order |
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

`4.0` is the project's Quad layout (L R Lrs Rrs). The table follows the interleaved
PCM returned by the [Dolby Equal-Power Speaker Renderer](module/dolby_equal_power_speaker_renderer/README.md). On 7.1 and 9.1 layouts,
rear surrounds precede side surrounds. Query `layout()->channels` when routing the output.

Multichannel WAV files use `WAVE_FORMAT_EXTENSIBLE` with `dwChannelMask = 0`: the file declares no
Windows speaker positions, and the PCM channel order is exactly the table above, never rearranged
into mask-bit order. Players, ASIO, DAWs and other devices have to map the channel numbers
themselves; this project guarantees the content and numbering of each PCM channel, not that a
downstream player recognises Dolby speaker positions on its own.

`--speaker-layout` accepts only the twelve names in the table; anything else fails as an unknown
layout.

Speaker rendering reads warp, trim and front/back balance from the programme. For 4.0,
5.1, 5.1.2 and 5.1.4, warp 0 pans directly and warp 1 stretches the floor coordinate
to $Y'=\min(2Y,1)$ before panning. Warp 2 and warp 3 keep the original Y and pan into
separate side and rear pairs. Warp 2 uses PLIIx to mix each rear into both surrounds.
Warp 3 uses Standard (Lo/Ro) to mix each rear into the surround on the same side.
Calibration follows the final layout. The renderer handles per-block gain, inactivity,
zones, elevation, size, snap, divergence, ISF and bed distribution. See the
[speaker guide](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.md) for the equations and timing.

The speaker and binaural renderers consume the supplied object planes and schedule each position block at its own time and ramp duration. The current JOC rebuilder produces one LFE and fifteen full-range object planes. ADM reads the first position block of each update. DAMF writes events
for successive blocks. Both export the same 15 full-range object slots.

## Library integration

The [E-AC-3 Decoder](module/eac3_decoder/README.md) and [JOC Rebuilder](module/joc_rebuilder/README.md) can be built independently with C++20. The current decoder wraps the FFmpeg command line. The rebuilder accepts in-memory PCM and returns [object audio frames](docs/object-audio.md). The [reconstruction guide](module/joc_rebuilder/docs/joc-rebuilder-math.md) explains the math in Chinese.

The standalone [Rosella Binaural Renderer](module/rosella_binaural_renderer/README.md) accepts the same object frames and returns interleaved stereo. See the [interface](module/rosella_binaural_renderer/docs/rosella-binaural.md) and [mathematics](module/rosella_binaural_renderer/docs/rosella-binaural-math.md) in Chinese.

The standalone [Multichannel PCM Source](module/multichannel_pcm/README.md) maps 2.0, 5.1 and 7.1 PCM to the same object audio frames. Each full-range channel becomes a fixed-position object. LFE stays on its own plane. Select `JOC_STREAM_IN_PCM_LAYOUT` for speaker or binaural rendering through the C streaming API. See the [layout and buffering rules](module/multichannel_pcm/docs/multichannel-pcm.md).

The engine and the file task are exposed by `joc_core.h`: `joc_task_validate` /
`joc_task_execute` run a file task and report state events through a callback, and
version 5 of the task configuration adds `bed_layout`. ABI 7 still reads version 4
configurations. For DAMF, the byte count and SHA-256 in `joc_task_result` refer to the
`.atmos` manifest.

Players and decoder components use `joc_stream.h`: the caller pushes E-AC-3 bytes
and the matching core PCM (or already-rebuilt objects16) at its own pace and pulls
rendered PCM. Both inputs may be chunked and must end at the same sample. If only the
surround phase flag changes midstream, streaming follows the current frame while
file tasks retain the initial flag.

```c
joc_stream_config config = {0};
config.struct_size = sizeof(config);
config.input = JOC_STREAM_IN_EAC3;      /* or JOC_STREAM_IN_PCM_OBJECTS16 */
config.output = JOC_STREAM_OUT_SPEAKER; /* or BINAURAL / PCM_OBJECTS16 */
config.speaker_layout_name = "5.1";
joc_stream* stream = NULL;
joc_stream_create(&config, &stream);
/* loop: joc_stream_push(...) / joc_stream_pull(...) */
joc_stream_flush(stream);
joc_stream_destroy(stream);
```

Contract: state is instance-private, so streams coexist; push and pull on one
instance must come from the same thread; rendering is stateful, so **this version
offers no seek** - repositioning means decoding from the start of the stream. Rosella buffers audio in batches and compensates for 961 or 448 samples of filterbank delay. `joc_stream_flush`
drains the binaural room tail.

## Layout

```text
include/     public C ABI: joc_core.h (engine/file task), joc_stream.h (streaming),
             eac3joc_core.h (low-level ABI 6)
include/joc/ shared PCM, object audio, speaker and binaural interfaces, status types
module/      eac3_decoder, emdf, oamd, joc_rebuilder, multichannel_pcm,
             dolby_equal_power_speaker_renderer, rosella_binaural_renderer,
             atmos_master_exporter
core/        api, cli, task, stream and shared foundation code
tests/       integration tests and public header checks
docs/        object audio model and mathematical overview
```

The [module guide](module/README.md) groups components by object audio generation, speaker rendering, binaural rendering and object audio export. Components can use their own names and share the object frame contract.

Each module owns its `README.md`, `CMakeLists.txt`, `include/`, `src/`, `docs/` and `tests/`. Link its CMake target for the include paths. For manual C++ builds use both `include/` and `module/<name>/include/`. See [EMDF](module/emdf/README.md) and [OAMD](module/oamd/README.md) for the standalone metadata parsers.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the sources of the QMF, binaural and JOC Huffman tables.

The ISF compressed base coefficients and layout descriptors are obtained from
lookup tables stored in the generated header (`module/dolby_equal_power_speaker_renderer/src/isf_tables.h`), which is
compiled into the binary with the code, so nothing reads a data file at run
time. Gain, size, priority, position, divergence, delta and refinement values are
computed in code, while the size kernel is generated from the speaker layout
region geometry and bed routing is derived from those layouts.

## Mathematical implementation

The main documented stages are:

- dense JOC differential reconstruction and dequantization;
- parameter-band mapping to 64 QMF subbands;
- cross-frame parameter interpolation (hard cut when no previous state exists, zero-matrix publishing after an object disappears);
- the frame-level JOC state machine (normal, hold, hard cut, core passthrough);
- analysis/inverse QMF, surround delay, and FIR state;
- the 1217-sample LFE delay with its sample-wise clipgain ramp;
- OAMD Q15 coordinate conversion;
- equal-power panning over target-layout regions;
- OAMD metadata application (per-block gain and inactive, zone/elevation, size kernel, snap, divergence, position refinement, priority size budget, ISF matrices, bed distribution);
- layout-dependent position compensation and sample-wise gain ramps;
- float32 and PCM24 output quantization;
- Rosella binaural rendering with two filterbanks, three distance profiles and dedicated LFE processing.

See the [mathematical notes](docs/math.en.md) for the equations used by the decoding
and rendering process.

## Compatibility note

### How `joc_clipgain` is applied

The implementation reads a 3-bit `x` and a 5-bit `y` and computes the frame target
`g = 2^(x-4)·(1 + y/32)`, ranging from 0.0625 to 15.75. The first frame after a reset uses
its target immediately. Later frames ramp from the previous target over the first 256 samples.
Each carrier and the LFE receive this gain sample by sample at the input, before any alignment
delay or QMF analysis. The LFE path then delays the signal by 1217 samples. Normal output is
clamped after synthesis or LFE delay, then scaled by the user gain. A varying gain cannot be
moved past the filters. [Sections 3 and 9 of the reconstruction guide](module/joc_rebuilder/docs/joc-rebuilder-math.md)
compare the implementation with the printed specification and trace a two-frame example.

`object_delay_samples` defaults to **1473** for OAMD event alignment. This accounts for a 256-sample initial offset when retained in the core PCM, plus 1217 samples of reconstruction delay. See [section 11.2 of the reconstruction guide](module/joc_rebuilder/docs/joc-rebuilder-math.md).

### `joc_dmx_config_idx` 0..4

All five configurations are covered: $N = 5, 7, 7, 5, 7$ with the phase switch
$\sigma(k) = (k \in \lbrace 3, 4 \rbrace)$ gating the Ls/Rs $-j$ rotation and the band-0 21-tap FIR together.
A 7-channel configuration needs an **8-channel** bed, mapped by channel code:

| $k$ | extra pair | decoder 8-channel order | JOC input (bed index) |
|---|---|---|---|
| 1 | Lb/Rb | FL FR FC LFE **BL BR** SL SR | 0 1 2 6 7 4 5 |
| 2 / 4 | Tfl/Tfr | FL FR FC LFE SL SR TFL TFR | 0 1 2 4 5 6 7 |

ffmpeg gets `-ac 6` only for the $N=5$ configurations; $N=7$ keeps the decoder's own layout
(`-ac 6` downmixes 5.1.2/7.1 into 5.1 and `-ac 8` remaps 5.1.2 into 7.1; both lose information).

**Cross-layer consistency** (section 11.2): the substreams' full-band channel count must equal $N$,
a non-zero `joc_ext_config_idx` is an unmapped variant, and a declared object count above 15 is
clamped to 15 and recorded as a diagnostic - those change the DSP input, so a mismatch is refused.
The extra pair's **identity** never reaches the DSP (section 10.1): when the dependent-substream
`chanmap` disagrees with $k$, the mismatch is recorded as a diagnostic and the frame still
renders, with the bed mapping following the channel codes the `chanmap` declares. The bed
layout the OAMD declares may hold more channels than the core substream codes (a 9.1.6 bed
with a 5.1 core, for example): only a core channel missing from that layout counts as a
mismatch. When one audio frame holds several EMDF containers carrying ID11/ID14, they
are scored by the association rule of section 8.2 and its Table 56: a container whose OAMD and JOC
payloads share a group id and whose ID14 parses completely wins, then one whose ID14 merely parses;
only a unique best score is used and the others are recorded as a diagnostic
(`emdf/extra_container_ignored`). The extra pair's 10-slot ADM skeleton placement ($k = 1 \to 6/7$,
$k \in \lbrace 2, 4 \rbrace \to 8/9$) is recorded, but bed channels are not output channels under the current
contract.

### Frame status and the JOC decode state machine

Every frame carries a status; a non-zero status is reported as a diagnostic. A non-zero status
makes the frame invalid for rendering, so the renderer holds the previous matrices or passes the
core PCM through instead of decoding that frame's matrix: 2 unsupported downmix configuration,
3 object count clamped to 15, 4 unknown parameter-band index, 5 invalid `offset_ts`, 6 trailing
data after byte padding, and 7 an ID14 payload that ends inside `joc_data`. A file task refuses a
`joc_dmx_config_idx` outside 0..4 earlier, in the metadata scan, as an unsupported variant.
Status 3 still yields the clamped object list for diagnostics, status 2 and 4 stop the parse at
the failing header field, and status 7 keeps the complete header, clipgain, sequence counter and
object parameters, with only the object matrices missing.

Status 7 is classified only when the EMDF container itself is complete: a container length past
the syncframe, or a payload too short for the 12-bit `joc_header`, stays a transport error, and
the file task and stream API additionally require the container's ID11 payload to parse. A
complete container whose payload ends inside `joc_data` takes the invalid-frame path (the
previous matrices are held), so decoding continues instead of stopping; the stream statistics
count those frames in `truncated_joc_frames`, and `joc_check_id14_padding` still reports
`JOC_ERR_BITSTREAM_TRUNCATED` for them.

Rendering then runs a per-frame state machine: normal, hold, hard cut, and core passthrough. An
unusable-JOC frame that arrives during normal rendering enters hold, where the previous frame-end
matrices keep being published; six consecutive unusable frames move the internal hold state on but
stay in hold, and a valid frame resynchronises the sequence number. A sequence number of 0 after
the renderer left its initial state, a sequence mismatch, or a change of the declared core channel
count is a hard cut: every object matrix is zeroed and each object's previous state becomes
the zero matrix, while a core channel count change also clears the LFE delay ring but keeps
the clipgain ramp state. Before the first valid frame the renderer passes the core PCM
through.

Before the first valid frame, missing JOC metadata gives delayed core passthrough.
Slots 0..7 carry LFE, L, R, C, Ls, Rs and the extra pair with a 1217-sample
delay. Unused slots are silent. After reconstruction starts, missing metadata
holds the previous frame-end matrices and applies them to new audio. A stream
without any valid JOC cannot establish a layout. Truncated payloads are counted
separately in `truncated_joc_frames`. See the [reconstruction guide](module/joc_rebuilder/docs/joc-rebuilder-math.md).

## License

MIT, see [LICENSE](LICENSE). Third-party provenance and patent boundaries are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
