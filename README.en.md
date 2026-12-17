# Dekophony

[简体中文](README.md) · [Modules](module/README.md) · [Application integration](docs/integration.md) · [Object audio](docs/object-audio.md) · [Signal chain and mathematics](docs/math.en.md)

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

Release archives are named `dekophony_windows.zip`, `dekophony_linux.zip` and `dekophony_macos.zip`. Extract the archive and run `.\dekophony.exe --version` on Windows or `./dekophony --version` on Linux and macOS from the package root. The examples below use local build paths.

The CLI uses `dekophony_core` and [six component libraries](module/README.md#共享库). Deploy all seven libraries from the same build. Keep the Windows DLLs beside `dekophony.exe` and the Linux or macOS shared libraries in `lib/`. On Windows, `lib/` contains the import libraries. To link components from your own application, install the C headers from the same source release.

- **E-AC-3 decoding** requires FFmpeg. The [E-AC-3 Decoder](module/eac3_decoder/README.md) wraps the FFmpeg command line. An in-house core decoder has yet to be implemented. The CLI checks `--ffmpeg PATH`, then the `FFMPEG` environment variable, then `ffmpeg` on `PATH`. Container input uses the first audio track.
- **Binaural rendering** requires a `.personalized_headphone` file. Rosella reads direction-dependent responses, distance parameters and the room model from this file. Other output modes work without it.
- Run `cmake --install build --config Release --prefix stage` to install the CLI, shared libraries and public C headers under `stage/`. Windows installs DLLs in `bin/` and import libraries in `lib/`. To skip tests and their utilities, configure with `-DDEKOPHONY_BUILD_TESTS=OFF`.
- **Optional tests** exercise decoding when CMake finds FFmpeg. You can specify the executable with `-DDEKOPHONY_TEST_FFMPEG:FILEPATH=...`. Set `-DDEKOPHONY_TEST_ROSELLA_MODEL:FILEPATH=...` to a model file to enable the binaural rendering and stream reset tests.
- [Component benchmarks](tests/benchmark/README.md) use synthetic signals to check timing, spatial movement and export behavior. Run `ctest --test-dir build -C Release -L benchmark -V` to see per-component timings and the libraries loaded.

## Process a track

The examples assume the first audio track in `input.m4a` contains E-AC-3 JOC. Each command selects a single output. Substitute your model path in the headphone example.

```sh
./build/dekophony input.m4a -o song.adm.wav
./build/dekophony input.m4a --damf --bed-layout 5.1 -o song.atmos
./build/dekophony input.m4a --speaker-layout 7.1.2 -o speakers.wav
./build/dekophony input.m4a --binaural --personalized-headphone "listener.personalized_headphone" -o headphones.wav
```

| Output | Selection | What you get |
|---|---|---|
| ADM BWF | Default | One WAV. The default 5.1 bed plus 15 objects gives 21 tracks. |
| DAMF | `--damf` | Three files with the same base name and extensions `.atmos`, `.atmos.audio` and `.atmos.metadata`. The default 0.1 bed gives 16 tracks. The 5.1 example above gives 21. |
| Speaker WAV | `--speaker-layout` | One of 12 layouts from 2.0 to 9.1.6. See the [layout and channel order table](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer.md). |
| Headphone WAV | `--binaural` | Stereo at 48 kHz. Defaults to Mid distance and the Public filter bank. Without an explicit path, the CLI looks for `HRTF/binaural.personalized_headphone` next to the executable. |

Without `-o`, the CLI writes to an `output/` directory next to the executable. The JOC file task writes a JSON report to `<output>.report.json` by default. Use `--report-json PATH` to choose a different location. Paths use UTF-8.

### Master beds, levels and compatibility

A bed is a set of tracks with fixed speaker labels. The JOC full-band signals occupy object tracks. Only the low-frequency effects (LFE) channel carries audio in the bed. The exporter writes silence to the other bed channels. Both formats accept `--bed-layout 5.1`, `7.1` and `7.1.2`. DAMF also accepts `0.1`. Changing the bed changes the track mapping and associated metadata. Objects and non-LFE bed channels default to Mid for binaural playback. LFE stays Off. DAMF encodes Mid as `undefined`, leaving the actual default to the receiving application.

**Both master formats use 48 kHz, 24-bit integer PCM.** The exporter scans the whole program. If any sample exceeds 1 in absolute value, it attenuates all tracks by the same amount to reach a sample peak of −0.1 dBFS before quantization. The CLI reports the reduction and the JSON field `master_attenuation_db` records its positive magnitude. Quantization truncates toward zero without dither. Allow about 184 MB per minute for temporary storage in the output directory, in addition to the final files.

Support for a 0.1 bed varies across applications. Select 5.1 explicitly if the receiving application expects a conventional bed. Some strict readers also flag ADM program names or DBMD. The [master export guide](module/atmos_master_exporter/docs/object-export.md) covers track numbering, metadata preservation and tested readers.

### Rendering, diagnostics and external PCM

- Speaker and headphone WAVs default to `float32`. Select `--speaker-format int24` or `--binaural-format int24` for integer output. On overload, `--clip-action` defaults to `ask`. For unattended runs choose `float32` to switch formats, `abort` to stop, or `continue` to allow clipping. The multichannel WAV channel mask is zero. Assign channels in layout order.
- `--duration 30` processes about 30 seconds from the start, rounding up to whole frames. `--gain-db -3` adjusts the reconstructed audio level. `--dry-run` validates the configuration. See `--help` for all options.
- `--bed PATH` supplies [decoded core PCM](module/eac3_decoder/docs/eac3-decoder.md) aligned to the input JOC stream. You still supply that stream. `--bed-layout` selects the master bed. `--keep-raw` saves 16 interleaved float32 channels before master attenuation, starting with LFE followed by objects 1 through 15.
- The CLI renders an existing 2.0, 5.1 or 7.1 WAV through the [Multichannel PCM Source](module/multichannel_pcm/README.md) without FFmpeg. `--input-layout` specifies the input layout, inferred from the channel count by default. `--speaker-layout` selects the target speakers. WAV input defaults to headphone output and requires a Rosella model in that mode.

```sh
./build/dekophony input.eac3 --metadata-only --print-metadata summary --report-json inspection.json
./build/dekophony input.eac3 --bed core.f32le --duration 30 --speaker-layout 5.1 -o preview.wav
./build/dekophony mix.wav --input-layout 5.1 --binaural --personalized-headphone "listener.personalized_headphone" -o mix-headphones.wav
./build/dekophony mix.wav --input-layout 5.1 --speaker-layout 7.1.2 -o mix-speakers.wav
```

WAV rendering runs at 48 kHz and defaults to that output rate. Use `--output-rate input` to convert back to the original rate. Run `--list-input-layouts` to list supported input layouts. Check the [channel order and WAV options](module/multichannel_pcm/docs/multichannel-pcm.md), especially the rear surrounds in 5.1. This path produces rendered WAV files only.

The diagnostic metadata view is limited to one position block and up to 16 slots. Reconstruction handles multiple position blocks. See the [JOC interface](module/joc_rebuilder/docs/joc-rebuilder.md) for diagnostic limits, damaged frames and consistency checks.

## How the modules connect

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

| Role | Components and further reading |
|---|---|
| Generate object audio | [JOC Rebuilder](module/joc_rebuilder/README.md) · [Reconstruction equations](module/joc_rebuilder/docs/joc-rebuilder-math.en.md) · [Multichannel PCM Source](module/multichannel_pcm/README.md) · [Channel mapping](module/multichannel_pcm/docs/multichannel-pcm-math.md) |
| Render to speakers | [Dolby Equal-Power Speaker Renderer](module/dolby_equal_power_speaker_renderer/README.md) · [Panning, calibration and downmix](module/dolby_equal_power_speaker_renderer/docs/dolby-equal-power-speaker-renderer-math.en.md) |
| Render to headphones | [Rosella Binaural Renderer](module/rosella_binaural_renderer/README.md) · [Binaural signal path](module/rosella_binaural_renderer/docs/binaural.en.md) · [Spherical harmonics and room convolution](module/rosella_binaural_renderer/docs/rosella-binaural-math.md) · [SIMD](module/rosella_binaural_renderer/docs/simd.en.md) |
| Export object audio | [Dolby Atmos Master Exporter](module/atmos_master_exporter/README.md) · [ADM and DAMF mapping](module/atmos_master_exporter/docs/object-export.md) |

The same JOC stream feeds two paths. The decoder supplies core PCM. The rebuilder reads complete syncframes and extracts ID14 matrix parameters and ID11 scene data from EMDF, matching them to the PCM by sample time. An ordinary PCM mix takes the separate fixed-position path.

The [E-AC-3 Decoder](module/eac3_decoder/README.md), [EMDF](module/emdf/README.md) and [OAMD](module/oamd/README.md) components support JOC reconstruction. Each builds independently. Implementations live side by side in `module/`. Their interfaces define their role.

## Integrate or replace a component

- **Sources and exporters** share the [object frame contract](docs/object-audio.md). A source supplies contiguous timestamps, planar PCM and a scene. An exporter maps them into a target format. The current master exporter expects 15 full-band slots plus LFE. Both renderers can consume the smaller frames produced by a conventional multichannel source.
- **Custom renderers** implement [`dekophony::speaker::Renderer`](include/dekophony/speaker_renderer.h) or [`dekophony::binaural::Renderer`](include/dekophony/binaural_renderer.h). A replacement core decoder implements [`dekophony::decoder::Decoder`](module/eac3_decoder/include/dekophony/eac3_decoder.h). Choose your own component name and select the implementation in the calling application. See [module integration](module/README.md).
- **Host applications** can run file tasks through [`dekophony_core.h`](include/dekophony_core.h) or push compressed data and matched PCM and pull audio through [`dekophony_stream.h`](include/dekophony_stream.h). The [object audio C ABI](docs/object-audio-abi.md) carries both scene metadata and PCM across library boundaries. The [integration guide](docs/integration.md) includes CMake and C examples.

## License and references

Dekophony uses the [MIT License](LICENSE). See [third-party notices](THIRD_PARTY_NOTICES.md) for resources and data tables.
