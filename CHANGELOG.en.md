# Changelog

[简体中文](CHANGELOG.md)

## v2.3.1

**In testing, Rosella binaural rendering took about half as long on average as in v2.3.0.**

### Rosella binaural rendering

- For each channel and time slot, the Public filter bank now performs QMF analysis with one 64-point complex FFT in place of two 128-point FFTs. Synthesis applies the standard subband mapping directly and computes several output rows in parallel on processors with AVX-512.
- Rosella processes 16 time slots at a time and retains separate filter histories for each object and distance profile. Room convolution transforms the input of each subband once and applies the full room response for each ear separately.
- When loading a pHRTF model, Rosella checks every directional projection coefficient for both ears. It reuses projection products for the same object only if the field offset is zero and each right-ear column exactly matches the corresponding left-ear column or its negation. All other models retain independent projections for each ear.

### Output compatibility

- Internal calculations retain Float64 precision. Object position interpolation, binaural mode switch timing and rendering latency are unchanged. Existing configurations and API calls need no changes.
- Int24 output matched v2.3.0 bit for bit on all real-world material tested. Only test streams designed to hit a quantization boundary showed a difference of 1 LSB.

## v2.3.0

**Each object can now switch binaural modes independently during playback.** Supply Off, Near, Mid or Far in object audio frames. Rosella switches modes at the specified sample, and the ADM BWF and DAMF exporters split each object into tracks according to the modes it uses.

### Rosella binaural rendering

- Mode changes are independent of position updates. Even a stationary object can switch modes within a processing block. Each distance profile retains its own filter history, and existing room reverberation decays naturally after a switch.
- In Off mode, Rosella uses equal-power stereo panning based on the object's horizontal position and keeps the dry signal aligned with the filtered paths. Objects without mode commands still use the configured profile, which defaults to Mid.

### ADM BWF and DAMF export

- The first object frame sets the full-band object count for the entire master. The exporter accepts 0 to 118 input objects. E-AC-3 JOC reconstruction still produces 15 full-band object slots and one LFE channel.
- Each object uses one track per distinct binaural mode. For example, Near → Mid → Near uses two tracks and reuses the first track when the object returns to Near. All tracks for an object share its complete spatial trajectory. Each sample goes only to the track for the current mode. LFE is written once.
- After splitting, the limits are 118 object tracks and 128 total tracks including the bed. If either limit is exceeded, the exporter reports an error with the required object track count. File tasks report the final track count and samples per track when export completes.
- The ADM BWF programme name changed from `EAC3JOC_Export` to `Atmos_Master`.

### Developer APIs and documentation

- The C++ `ObjectRenderState` now has an optional `binaural_mode` field. Omitting it keeps the object's previous mode. Switching modes requires no additional input PCM planes.
- The object frame C ABI is now v2. Updated receivers still accept v1 frames. The C++ `FrameWriter` sends v2 only for frames with mode commands and v1 otherwise.
- `dekophony_object_frame_init` defaults to v2. When constructing C frames for a v1-only receiver, omit mode commands and set `abi_version` to `DEKOPHONY_OBJECT_AUDIO_ABI_V1`.
- Expanded the Rosella mathematical model to cover mode changes and filter state. Added an English guide to ADM BWF and DAMF export.

## v2.2.0

**Dekophony now reads `.eb3` files encoded in Blu-ray mode.** You can scan metadata, render audio and export masters without removing the embedded timecode first.

### File input and JOC reconstruction

- The demuxer identifies EB3 by the 16-byte timecode header that precedes each audio frame group. It preserves the core and dependent substreams and derives playback time from the sample count. Files without timecode still use the raw bitstream reader.
- Fixed a JOC reconstruction error when EMDF metadata spans multiple audio blocks in one E-AC-3 syncframe. Earlier versions could mistake intervening audio data for matrix parameters even when parsing succeeded. Dekophony now reassembles the fragments in audio block order before extracting JOC and OAMD payloads.

### Output file checksums

- SHA-256 computation now uses hardware acceleration automatically on x86-64 and ARM64 processors with the required SHA instructions. Other processors continue to use the portable implementation.
- If the main output file cannot be opened or read in full during checksum calculation, the file task now reports an I/O error. This prevents it from returning a checksum based on only part of the file.

### System compatibility and release packages

- Linux packages are now built on Ubuntu 22.04 (glibc 2.35). The macOS deployment target has been lowered to 13.3 to support older systems.
- GitHub Actions artifacts and release archives now include the version in their names, for example `dekophony_v2.2.0_linux.zip`. Update any download scripts that use fixed filenames.

### Developer APIs and documentation

- The new C++ functions `dekophony::eac3::read_skip_fields` and `dekophony::emdf::parse_fragments` locate `skipfld` fields in audio blocks and parse fragmented metadata without synthesizing PCM. The existing C function `dekophony_extract_payload` can now extract payloads that span multiple fields. The C ABI is unchanged.
- Documented the origin of the Rosella Public filter bank coefficients, how to reproduce the 10-tap QMF synthesis kernel independently and the measured reconstruction errors. The built-in coefficients are unchanged.
- The E-AC-3 coefficient tables now cite the relevant standards, editions and table numbers. The test suite no longer includes the table extraction and dump tools that relied on external reference material.

## v2.1.0

**Dekophony now includes an E-AC-3 decoder and container demuxers.** You can read JOC metadata, render audio and export masters without installing FFmpeg. The decoder produces core PCM on demand, eliminating the temporary PCM file for the full track.

### File input and track selection

- Added native E-AC-3 track extraction from MP4/M4A, fragmented MP4, Matroska (MKV/MKA) and MPEG-TS/M2TS. Use `--init-segment` to supply the initialization segment for a standalone fragmented MP4 media segment.
- Added `--audio-language` to set a preferred language and `--audio-track` to select an MP4 track ID, Matroska track number or TS PID. Use the new `--program` option to restrict selection to one TS program.
- Added support for MP4/M4A files whose composition offset table (`ctts`) covers too few or too many samples.

### Command-line pipes

- Use `-` in place of a filename to receive raw E-AC-3 on stdin from an external demuxer. The CLI saves the compressed stream temporarily. Once input ends, it uses the embedded JOC metadata to render audio or export a master.
- Added real-time rendering of 48 kHz multichannel WAV and headerless interleaved float32 PCM from stdin. The CLI reads the channel count from the WAV header. For raw PCM, use `--input-format f32le` and select 2.0, 5.1 or 7.1 with `--input-layout`.

### Developer APIs and migration

- Added the C++ streaming decoder `RawDecoder`. It accepts compressed data in chunks and returns multichannel PCM at the original sample rate, along with speaker positions, sample timestamps and error concealment status.
- Added a C++ demuxing API that extracts audio packets and timestamps from files, memory or a random-access read callback.
- Removed `--ffmpeg`, the `ffmpeg_path` file task field and the legacy decoder factories. To create the built-in decoder, use `dekophony_eac3_create_default` in C or `make_default_decoder()` in C++.
- Replaced `dekophony_eac3_input_create` with `dekophony_eac3_input_create_selected`. Both this function and the new `dekophony_task_execute_with_input` accept a `dekophony_input_selection` or `NULL` for automatic track selection.
- Updated `dekophony_task_config` to version 6 and the E-AC-3 module ABI to 2. File tasks reject v4 and v5 configurations. Applications that use file tasks or call the module directly must be rebuilt and relinked with the new headers.

### Fixes

- Corrected the OAMD payload count (`oamd_payloads`) in task reports for metadata scans, loudspeaker rendering and ADM BWF and DAMF exports.

## v2.0.0

**JustOneCacophony is now Dekophony.** Version 2.0 separates object audio generation, rendering, and export into independent components. You can feed your own object audio directly to either renderer or send the output of the JOC Rebuilder to your own renderer or exporter.

### Modular architecture and shared interfaces

- Six components now have their own build targets and shared libraries. Applications can link just the components they need for E-AC-3 decoding, JOC reconstruction, multichannel PCM input, equal-power loudspeaker rendering, Rosella binaural rendering, or Dolby Atmos master export.
- `ObjectAudioFrame` carries object PCM, spatial metadata, and sample timing together. The `dekophony_object_frame` type in version 1 of the object audio C ABI lets components share audio buffers across libraries without intermediate files.
- The streaming API accepts object frames directly. Applications can also receive frames from the JOC Rebuilder or the multichannel PCM source through a callback.
- The E-AC-3 decoder supplies base PCM to the JOC Rebuilder through a common interface. The default backend in v2.0.0 invoked the FFmpeg CLI. You can replace it without changing downstream components.

### Rendering and master export

- The main CLI now reads 2.0, 5.1, and 7.1 WAV files directly. It maps each channel to a fixed position for loudspeaker or binaural rendering.
- New DAMF export (`--damf`) defaults to a 0.1 bed containing only the LFE channel. Use `--bed-layout 5.1` if the receiving application requires a conventional bed.
- The default ADM BWF bed changes from 7.1.2 to 5.1. With 15 objects, this reduces the track count from 25 to 21. Use `--bed-layout 7.1.2` to keep the previous layout.
- Both formats use 48 kHz, 24-bit PCM. If a sample on any track exceeds full scale, the exporter attenuates all tracks equally to bring the peak to −0.1 dBFS before quantization. It reports the attenuation applied.

### Key changes since 1.x

- The CLI has been renamed from `joc_cli` to `dekophony`. Update your scripts and deploy the CLI with `dekophony_core` and all six component libraries from the same release.
- Rosella now handles all binaural rendering. Support for `.jochrtf` has been removed. Use `--personalized-headphone` to specify a `.personalized_headphone` model.
- The high-level C API now uses the `dekophony_*` prefix in place of `joc_*`. Compared with v1.3.4, the core ABI version has changed from 6 to 8 and the low-level `ejoc_*` ABI version from 4 to 6. Recompile and relink with the matching headers. Release archives retain `lib/`. To install the C headers, build the matching source release and run `cmake --install`.
