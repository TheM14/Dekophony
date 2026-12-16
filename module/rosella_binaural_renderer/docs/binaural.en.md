# Rosella Binaural Renderer

[中文](binaural.md) · [Build and example](../README.md) · [C++ interface](rosella-binaural.md) · [Signal model](rosella-binaural-math.md) · [Project](../../../README.en.md)

Rosella renders [object audio](../../../docs/object-audio.md) to 48 kHz stereo using a listener-supplied `.personalized_headphone` model. It reads the directional responses, ear geometry, distance profiles and room coefficients from JSON. The model is loaded once and is not distributed with the project.

## Render a file

```sh
dekophony input.m4a --binaural --personalized-headphone "HRTF/listener.personalized_headphone" -o headphones.wav
dekophony input.m4a --binaural --binaural-mode near --rosella-filterbank 2
```

Without an explicit path the CLI looks for `HRTF/binaural.personalized_headphone` relative to the executable. A missing model is an error. Both `--personalized-headphone` and `--rosella-filterbank` require `--binaural`.

`--binaural-mode` defaults to `mid`. The `near` profile has no room send. The `mid` and `far` profiles each use their own distance parameters and contribute to both direct and room sound. LFE uses a fixed low-frequency response in both ears. The `off` setting is reserved for [master export](../../atmos_master_exporter/docs/object-export.md) metadata.

| `--rosella-filterbank` | Bank | Low-band taps | High-band delay | Compensated latency |
| --- | --- | ---: | ---: | ---: |
| 1 (default) | Public | 13 | 6 slots | 961 samples |
| 2 | Captured | 11 | 3 slots | 448 samples |

A slot contains 64 samples. The choice sets the analysis and synthesis tables, history, startup skip and flush length together. Both sets of tables are embedded. See the [filterbank notes](rosella_filterbank.en.md).

`--binaural-tail-seconds` sets the silence budget for draining the room, with a default of 5 seconds. The file writer trims trailing near-silence using `--binaural-tail-threshold` (default `1e-8`). Rosella processes 98304 samples per batch. The compatibility option `--binaural-chunk-frames` has no effect. `--binaural-format` accepts `float32` (default) or `int24`.

Zero for either tail option selects its default in the file pipeline. The standalone C++ factory accepts an explicit zero-second tail. See [section 9](rosella-binaural-math.md) for the distinction between filter-bank latency, drained output and file trimming.

## Integration

- **C++** — Link `rosella_binaural_renderer` and call `dekophony::rosella::create` to get a `dekophony::binaural::Renderer`. Submit consecutive object frames, collecting the interleaved doubles from each `render` and the final `finish`. The input plane count stays fixed within each programme. See the [example](../README.md).
- **File tasks** — Set `dekophony_task_config.operation = DEKOPHONY_OP_BINAURAL` and supply `personalized_headphone_path`. The task handles reconstruction, rendering and WAV output.
- **Streaming** — Set `dekophony_stream_config.output = DEKOPHONY_STREAM_OUT_BINAURAL` and supply `personalized_headphone_path`. Feed E-AC-3 and matched core PCM, fixed object planes or [multichannel PCM](../../multichannel_pcm/docs/multichannel-pcm.md). A pull may yield zero while the renderer is buffering. At EOF call `dekophony_stream_flush` and keep pulling until empty.

Both C configurations take a UTF-8 model path. Values 1, 2 and 3 for `binaural_mode` select Near, Far and Mid respectively. Zero selects Mid. A zero `rosella_filterbank` selects Public. Zero-initialize reserved fields. The high-level `dekophony_*` ABI is 8.

The low-level [`ejoc_*` ABI](../../../include/eac3joc_core.h) is now 6. The binaural functions that accepted directional fields, complex gains or room coefficients directly have been removed. Hosts using those functions must migrate to the file, streaming or standalone C++ interface above, supply a Rosella model and relink.

[Data and coefficient sources](../../../THIRD_PARTY_NOTICES.md)
