# Changelog

[简体中文](CHANGELOG.md)

## Unreleased

## v2.0.0

**JustOneCacophony is now Dekophony.** Version 2.0 separates object audio generation, rendering, and export into independent components. You can feed your own object audio directly to either renderer or send the output of the JOC Rebuilder to your own renderer or exporter.

### Modular architecture and shared interfaces

- Six components now have their own build targets and shared libraries. Applications can link just the components they need for E-AC-3 decoding, JOC reconstruction, multichannel PCM input, equal-power loudspeaker rendering, Rosella binaural rendering, or Dolby Atmos master export.
- `ObjectAudioFrame` carries object PCM, spatial metadata, and sample timing together. The `dekophony_object_frame` type in version 1 of the object audio C ABI lets components share audio buffers across libraries without intermediate files.
- The streaming API accepts object frames directly. Applications can also receive frames from the JOC Rebuilder or the multichannel PCM source through a callback.
- The E-AC-3 decoder supplies base PCM to the JOC Rebuilder through a common interface. The current backend still invokes the FFmpeg CLI. You can replace it without changing downstream components.

### Rendering and master export

- The main CLI now reads 2.0, 5.1, and 7.1 WAV files directly. It maps each channel to a fixed position for loudspeaker or binaural rendering.
- New DAMF export (`--damf`) defaults to a 0.1 bed containing only the LFE channel. Use `--bed-layout 5.1` if the receiving application requires a conventional bed.
- The default ADM BWF bed changes from 7.1.2 to 5.1. With 15 objects, this reduces the track count from 25 to 21. Use `--bed-layout 7.1.2` to keep the previous layout.
- Both formats use 48 kHz, 24-bit PCM. If a sample on any track exceeds full scale, the exporter attenuates all tracks equally to bring the peak to −0.1 dBFS before quantization. It reports the attenuation applied.

### Key changes since 1.x

- The CLI has been renamed from `joc_cli` to `dekophony`. Update your scripts and deploy the CLI with `dekophony_core` and all six component libraries from the same release.
- Rosella now handles all binaural rendering. Support for `.jochrtf` has been removed. Use `--personalized-headphone` to specify a `.personalized_headphone` model.
- The high-level C API now uses the `dekophony_*` prefix in place of `joc_*`. Compared with v1.3.4, the core ABI version has changed from 6 to 8 and the low-level `ejoc_*` ABI version from 4 to 6. Recompile and relink with the matching headers. Release archives retain `lib/`. To install the C headers, build the matching source release and run `cmake --install`.
