# Dekophony

[简体中文](README.md) · [Modules and mathematics](module/README.md#组件职责与接口) · [Application integration (Chinese)](docs/integration.md) · [Object audio](docs/object-audio.en.md)

Dekophony is an open-source C++20 framework for decoding and rendering object audio. It reconstructs object waveforms and spatial metadata from **E-AC-3 JOC**. You can render the scene to loudspeakers or headphones, or export an **ADM BWF** or **DAMF** master. Both renderers can also play a multichannel PCM mix by placing each channel at a fixed position.

Modules exchange audio, scene data and sample positions in memory through [`ObjectAudioFrame`](include/dekophony/object_audio.h). Use the command line to process a file, or link individual components into an application and supply your own sources or renderers.

## Build and run

You need CMake 3.20 or later, C and C++20 compilers and a standard library with `std::barrier`. Run these commands from the repository root with Ninja available. On Windows you can use Visual Studio 2022's x64 Developer PowerShell.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/dekophony --help
```

`-h` and `--help` show Simplified Chinese in Chinese locales and English otherwise. Windows uses the current user’s display language. Linux and macOS use the first nonempty value of `LC_ALL`, `LC_MESSAGES` and `LANG`, in that order. Use `--help=zh` or `--help=en` to select the help language explicitly.

On Windows, the explicit executable path is `.\build\dekophony.exe`. With a multi-configuration generator such as Visual Studio, add `--config Release` to the build and `-C Release` to CTest. Look for executables under `build/Release/`. The [CI workflow](.github/workflows/ci.yml) covers Windows, Linux and macOS.

Extract `dekophony_windows.zip`, `dekophony_linux.zip` or `dekophony_macos.zip` with all seven libraries from the same build. Keep the directory structure intact. Run `.\dekophony.exe --version` on Windows or `./dekophony --version` on Linux and macOS from the package root. See [installation](docs/integration.md#直接调用组件) for matching C headers.

- **E-AC-3 input** supports elementary streams, MP4/M4A, fragmented MP4, Matroska (MKV/MKA) and MPEG-TS/M2TS. [Native demux and decoding](module/eac3_decoder/README.en.md#track-selection-and-timing) run without FFmpeg.
- **Binaural rendering** requires a `.personalized_headphone` file. Rosella reads direction-dependent responses, distance parameters and the room model from this file. Other output modes work without it.
- **Optional tests** use FFmpeg, when available, to encode a short E-AC-3 stream for the native decoder tests and [benchmarks (Chinese)](tests/benchmark/README.md). Some binaural tests also require a local headphone model. To skip tests, pass `-DDEKOPHONY_BUILD_TESTS=OFF` at configure time.

## Command-line usage

The examples assume `input.m4a` contains one E-AC-3 JOC track. The reader skips AAC and other codecs. Each command selects a single output. Substitute your model path in the headphone example.

```sh
./build/dekophony input.m4a -o song.adm.wav
./build/dekophony input.m4a --damf --bed-layout 5.1 -o song.atmos
./build/dekophony input.m4a --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony input.m4a --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
```

Use `--audio-language jpn` to prefer Japanese or `--audio-track 2` to select a native track ID. For TS, `--program 1 --audio-track 257` selects PID 257 (decimal) in program 1. For a separate MP4 media segment, use `./build/dekophony media.m4s --init-segment init.mp4 -o song.adm.wav`. Rendering and master export require JOC in the selected track.

| Output | Selection | What you get |
|---|---|---|
| ADM BWF | Default | One WAV. The default 5.1 bed plus 15 objects gives 21 tracks. |
| DAMF | `--damf` | Three files with the same base name and extensions `.atmos`, `.atmos.audio` and `.atmos.metadata`. The default 0.1 bed gives 16 tracks. The 5.1 example above gives 21. |
| Speaker WAV | `--speaker-layout` | One of 12 layouts from 2.0 to 9.1.6. See the [layout and channel order table](module/dolby_equal_power_speaker_renderer/README.en.md#output-and-channel-order). |
| [Headphone WAV](module/rosella_binaural_renderer/README.en.md#file-rendering) | `--binaural` | Stereo at 48 kHz. Defaults to Mid distance and the Public filter bank. Without an explicit path, the CLI looks for `HRTF/binaural.personalized_headphone` next to the executable. |

Without `-o`, the CLI writes to an `output/` directory next to the executable. The JOC file task writes a JSON report to `<output>.report.json` by default. Use `--report-json PATH` to choose a different location. Paths use UTF-8.

**Both master formats use 48 kHz, 24-bit integer PCM.** Only LFE carries audio in the bed. When the absolute sample peak exceeds 1, all tracks are attenuated together to −0.1 dBFS before truncation toward zero without dither. The JSON field `master_attenuation_db` records the positive reduction. Object gain remains in the metadata. Allow about 184 MB per minute for temporary storage.

Both formats support 5.1, 7.1 and 7.1.2 beds. DAMF also supports 0.1. Objects and non-LFE bed channels default to Mid, encoded as `undefined` in DAMF. LFE stays Off. Check the [Atmos Master Exporter README](module/atmos_master_exporter/README.en.md) and [export guide (Chinese)](module/atmos_master_exporter/docs/object-export.md) for 0.1 compatibility and strict ADM readers that flag programme names or DBMD.

### Rendering, diagnostics and external PCM

- Speaker and headphone WAVs default to `float32`. Select `--speaker-format int24` or `--binaural-format int24` for integer output. On overload, `--clip-action` defaults to `ask`. For unattended runs choose `float32` to switch formats, `abort` to stop, or `continue` to allow clipping. The multichannel WAV channel mask is zero. Assign channels in layout order.
- `--duration 30` processes about 30 seconds from the start, rounding up to whole frames. `--gain-db -3` adjusts the reconstructed audio level. `--dry-run` validates the configuration. See `--help` for all options.
- `--bed PATH` supplies [decoded core PCM](module/eac3_decoder/README.en.md#pcm-frame-format-and-channel-order) aligned to the input JOC stream. You still supply that stream. `--bed-layout` selects the master bed. `--keep-raw` saves 16 interleaved float32 channels before master attenuation, starting with LFE followed by objects 1 through 15.

```sh
./build/dekophony input.eac3 --metadata-only --print-metadata summary --report-json inspection.json
./build/dekophony input.eac3 --bed core.f32le --duration 30 --speaker-layout 5.1 -o preview.wav
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o mix-speakers.wav
```

Render an existing 2.0, 5.1 or 7.1 WAV without FFmpeg. The CLI infers the input layout from the channel count and defaults to headphone output with a Rosella model. Rendering runs at 48 kHz. Use `--output-rate input` to convert back to the original rate. Run `--list-input-layouts` and check [channel order](module/multichannel_pcm/README.en.md#cli-wav-input), especially the rear surrounds in 5.1. This path produces rendered WAV files only.

The diagnostic metadata view is limited to one position block and up to 16 slots. Reconstruction handles multiple position blocks. See the [JOC interface](module/joc_rebuilder/README.en.md#file-tasks-bitstream-validation-and-streaming) for diagnostic limits, damaged frames and consistency checks.

## Modules and data flow

```mermaid
flowchart TB
    stream["E-AC-3 JOC"] --> decoder["E-AC-3 Decoder"]
    decoder -->|CorePcmFrame| joc["JOC Rebuilder"]
    stream -->|"Syncframes with EMDF"| joc
    pcm["2.0 / 5.1 / 7.1 PCM"] --> fixed["Multichannel PCM Source"]
    joc --> frame["ObjectAudioFrame"]
    fixed --> frame
    frame --> speaker["Dolby Equal-Power Speaker Renderer"]
    frame --> rosella["Rosella Binaural Renderer"]
    frame -->|"15 object slots + LFE"| exporter["Dolby Atmos Master Exporter"]
    speaker --> channels["Multichannel PCM"]
    rosella --> stereo["Stereo PCM"]
    exporter --> master["ADM BWF / DAMF"]
```

The same JOC stream feeds two paths. The [E-AC-3 Decoder](module/eac3_decoder/README.en.md) supplies core PCM. The [JOC Rebuilder](module/joc_rebuilder/README.en.md) reads complete syncframes and extracts ID14 matrix parameters ([EMDF](module/emdf/README.en.md)) and ID11 scene data ([OAMD](module/oamd/README.en.md)), matching them to the PCM by sample time. An ordinary PCM mix takes the separate [Multichannel PCM Source](module/multichannel_pcm/README.en.md) fixed-position path.

The mathematical models cover [E-AC-3 decoding](module/eac3_decoder/docs/eac3-decoder-math.en.md), [JOC reconstruction](module/joc_rebuilder/docs/joc-rebuilder-math.en.md), [multichannel PCM mapping](module/multichannel_pcm/docs/multichannel-pcm-math.en.md), [speaker rendering](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.en.md), and [binaural rendering](module/rosella_binaural_renderer/docs/rosella-binaural-math.en.md). See [module interfaces (Chinese)](module/README.md) for how to replace a component.

Host applications can run file tasks through [`dekophony_core.h`](include/dekophony_core.h) or stream audio through [`dekophony_stream.h`](include/dekophony_stream.h). The [object audio C ABI (Chinese)](docs/object-audio-abi.md) carries scene metadata and PCM across library boundaries.

## License and references

Dekophony uses the [MIT License](LICENSE). See [third-party notices](THIRD_PARTY_NOTICES.md) for resources and data tables.
