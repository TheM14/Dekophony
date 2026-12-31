# Track Mapping, Metadata, and Compatibility for ADM BWF and DAMF

[中文](object-export.md) · [Module README](../README.en.md) · [CLI usage](../README.en.md#command-line-usage) · [Object audio model](../../../docs/object-audio.en.md) · [Standalone tests](../tests/test_master_export.cpp)

An object-audio master pairs each waveform with the time-varying position, gain, and size that describe it. A receiving renderer uses this information to reproduce the programme on its own playback layout. The exporter preserves the waveforms and their spatial metadata together.

The first accepted `ObjectAudioFrame` fixes the number $M$ of full-band object slots (`object_count`) for the entire master. Plane 0 carries the low-frequency effects (LFE) signal. Each of the remaining $M$ planes carries one full-band waveform.

A **Bed** groups tracks with fixed loudspeaker labels. Only the LFE track carries audio in the exported Bed. The exporter writes zeros to the remaining Bed tracks to accommodate the selected layout. A full-band signal declared as a fixed input channel retains its own object track and a fixed spatial coordinate. A larger output Bed does not duplicate that signal.

---

## 1. Bed Layouts and Track Assignment

Let $B$ be the number of Bed tracks and $R$ the number of physical object tracks after splitting by binaural mode. The limits are $0 \le M \le R \le 118$ and $B + R \le 128$. For $M = 0$, the file contains only the Bed. The table gives one-based track numbers for a JOC programme with $M = R = 15$.

| Bed | Bed channels in file order | LFE track | Object tracks | Total | ADM BWF | DAMF |
|---|---|---:|---|---:|---|---|
| 0.1 | LFE | 1 | 2–16 | 16 | Unsupported | Default |
| 5.1 | L, R, C, LFE, Ls, Rs | 4 | 7–21 | 21 | Default | Optional |
| 7.1 | L, R, C, LFE, Lss, Rss, Lrs, Rrs | 4 | 9–23 | 23 | Optional | Optional |
| 7.1.2 | L, R, C, LFE, Lss, Rss, Lrs, Rrs, Lts, Rts | 4 | 11–25 | 25 | Optional | Optional |

With one mode per object, zero-based slot $o$ ($0 \le o < M$) corresponds to [input plane](../../../docs/object-audio.en.md#samples-and-planes) $o+1$, interleaved column $B+o$, and physical track $B+1+o$. The first object occupies plane 1 and appears on track 7 with a 5.1 Bed or track 2 with a 0.1 Bed. Slot 3 occupies plane 4 and appears on track 10 or 5, respectively. The zero-based LFE column is 0 for 0.1 and 3 for the other layouts.

Each format defaults to the smallest Bed the exporter supports for that format. Section 4 describes DAMF event IDs. Section 6 covers 0.1 compatibility.

### Dynamic Binaural Modes and Physical Tracks

Both writers assign a fixed binaural mode to each physical track. The [Pro Tools ADM export guide](https://apps.avid.com/ProToolsHelp/version2025.12/enu/Content/Pro%20Tools%20Reference%20Guide/Part10_Surround/Export_ADM_files.htm) lists binaural settings as static metadata. DAMF includes `binauralRenderMode` in individual events, but readers may discard subsequent changes to that field on the same track.

The [exporter](../src/master_exporter.cpp) routes samples at the exact times specified by [per-object binaural commands](../../../docs/object-audio.en.md#per-object-binaural-modes). Each object starts in `Options::binaural_mode` and retains that default until its first explicit command. When several commands take effect at the same sample, the last explicit command wins. A mode counts if it covers at least one sample in the programme, even if the waveform is silent throughout that interval.

Let $k_o$ be the number of distinct modes used by slot $o$. The number of physical object tracks is

$$
R = \sum_{o=0}^{M-1} k_o.
$$

Tracks are grouped by input slot. Within each slot, the order is Off (0), Near (1), Far (2), then Mid (3). If the caller sets the initial mode to Unspecified (4) and it covers at least one sample, its track comes last.

All tracks derived from one slot share its complete spatial trajectory. At each sample, only the track for the current mode receives the waveform. The other tracks receive zeros. For example, Near → Mid → Near uses two tracks, with the last interval returning to the first track. Summing those tracks sample by sample recovers the original object after the same programme attenuation and quantization. The exporter writes LFE once.

For 20 objects using all four modes, the exporter writes 80 object tracks. A 5.1 Bed brings the total to 86 tracks. If splitting exceeds either limit, `finalize()` returns `DEKOPHONY_ERR_INVALID_ARGUMENT` and reports the required number of object tracks.

---

## 2. PCM Spooling, Peak Protection, and Quantization

During each `write()` call, the [shared PCM writer](../src/master_pcm_spool.cpp) measures the sample peak and spools $M+1$ interleaved `float32` channels to the output directory. The temporary path appends `.spool.f32` to the main output path. If that file already exists, `open()` fails and leaves it intact. The spool requires $48000 \times 60 \times (M+1) \times 4$ bytes per minute in addition to the finished master. Completion, cancellation, and I/O failure release the temporary file.

Once the peak is known, `finalize()` reads back at most 4096 samples per input channel at a time. The writer routes object samples and fills silent Bed tracks while packing each block. Even if the programme peak occurs at the final sample, the same gain applies from the first sample onward. Decoding and reconstruction run once, and the full programme need not reside in memory.

### Programme Gain and 24-Bit PCM

The [Dolby Atmos Music Delivery Playbook, p. 7](https://www.dolby.com/siteassets/dolby-creator-lab/dolby-atmos-music-accelerator/dolby-atmos-music-delivery-playbook-1.pdf#page=7) specifies 48 kHz, 24-bit PCM for ADM BWF music masters. The [Dolby Atmos Master ADM Profile v1.0, Table 23](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=16) requires the `bitDepth` of each `audioTrackUID` to match the audio data. Dekophony uses this sample rate and bit depth for both ADM BWF and DAMF.

Let $x_c[n]$ denote sample $n$ of input plane $c$, where $c = 0$ denotes LFE and $1 \le c \le M$ denotes a full-band object. With full scale at unit magnitude, the programme sample peak is $P = \max_{c,n} |x_c[n]|$ over all planes and all exported samples.

An amplitude ratio $r > 0$ corresponds to $20\log_{10} r$ dB. The target level of −0.1 dBFS therefore corresponds to a linear magnitude $T = 10^{-0.1/20} \approx 0.988553095$. **Only a peak above full scale triggers attenuation.** Above that threshold, the common gain $g$ satisfies $gP = T$. Combining both cases gives

$$
g =
\begin{cases}
1, & P \le 1,\\
T / P, & P > 1.
\end{cases}
$$

The exporter reports attenuation as a positive quantity $A = -20\log_{10} g$ in dB. For example, suppose the last track reaches $-2$ at the end of the programme and no sample exceeds 2 in magnitude. Then $P = 2$ and the attenuation is approximately $6.121\thinspace\mathrm{dB}$. An early sample of $0.5$ becomes approximately $0.247138$, and the final $-2$ becomes approximately $-0.988553$. Unity gain applies at $P = 1$ and below, including silence.

The exporter converts $g x_c[n]$ back to `float32` before [24-bit quantization](../../../core/foundation/pcm24.h). The quantizer clamps the value to `[-1, 1]`, multiplies by $2^{23}-1 = 8388607$ in single precision, and truncates toward zero without dither. For instance, an unattenuated sample of `-0.5` scales to `-4194303.5` and is stored as `-4194303`. Each sample occupies three bytes, little-endian in ADM BWF and big-endian in DAMF.

| Quantity | C++ `stats()` | CLI master JSON report |
|---|---|---|
| Input sample peak $P$, accumulated from the first frame | `input_peak` | `master_input_peak` |
| Final attenuation $A$, zero if no attenuation was applied | `attenuation_db` | `master_attenuation_db` |
| Linear sample peak after attenuation and before quantization | `output_peak` | `output_peak` |

When attenuation is applied, the CLI displays one warning even with `--quiet`. C file tasks report the input peak and attenuation in a `DEKOPHONY_EV_WARNING` event. In `dekophony_task_result` and the corresponding C API JSON output, `output_peak` holds the attenuated peak and `output_over_unity_values` is zero.

A common gain preserves relative track levels, timing, and spatial metadata. This check covers discrete track samples only. Inter-sample true peaks, levels after applying object gains, and peaks in the rendered mix require separate measurements at the corresponding playback or rendering stage.

---

## 3. ADM BWF

The [ADM writer](../src/adm_writer.cpp) produces a little-endian RF64 WAVE file at 48 kHz. Each sample instant occupies $3(B+R)$ bytes. For $N$ samples per track, the audio payload contains $3N(B+R)$ bytes. These quantities determine the channel count, byte rate, and block alignment in the `fmt ` chunk and the size fields in `ds64`. An odd-length data chunk receives one zero byte of padding. The audio length excludes that byte.

### Track References and Binaural Metadata

The [ADM metadata writer](../src/adm_metadata.cpp) generates three related chunks.

| Chunk | Mapping to physical tracks |
|---|---|
| `axml` | One DirectSpeakers Bed and $R$ separate objects. The Bed channels share pack `AP_00011001`. Object packs and channel formats follow output object order. Each object's track UID identifies its physical track. |
| `chna` | $B+R$ records. Zero-based column $t$ corresponds to track $t+1$. Its UID consists of `ATU_` followed by the track number in eight hexadecimal digits. TrackFormat and PackFormat references match the XML. |
| `dbmd` | Segment 10 records the track count and lists the $B$ Bed modes followed by the $R$ object modes in physical track order. Track 4 is LFE and always carries mode 0. Segment length follows the track count. The writer recomputes the checksum and retains the programme trim and warp settings. |

Segment 9 of `dbmd` reserves separate 32-byte fields for the creation and rendering tools. The writer stores `Dekophony` in both fields, pads the remaining bytes with zeros, and recomputes the segment checksum.

**Worked example.** With a 5.1 Bed, the first object occupies track 7 with UID `ATU_00000007`, object ID `AO_1007`, and pack `AP_00031001`. With a 7.1.2 Bed, the same object occupies track 11 with UID `ATU_0000000b` and object ID `AO_100b`. Its pack remains `AP_00031001`. Changing the Bed leaves the object's coordinates and block times unchanged.

The per-track DBMD codes are Off (0), Near (1), Far (2), Mid (3), and Unspecified (4). For the default 5.1 Bed, the entries for L, R, C, LFE, Ls, and Rs are `3, 3, 3, 0, 3, 3`. With the default settings and no per-object commands, all subsequent object entries are 3. Importers differ in their support for DBMD.

### Bed Coordinates and Object Trajectories

The 5.1 surround channels `RC_Ls` and `RC_Rs` occupy $(-1,-0.36397,0)$ and $(1,-0.36397,0)$, respectively. In 7.1 and 7.1.2, the side surrounds `RC_Lss` and `RC_Rss` lie at $y=0$, and the rear surrounds lie at $y=-1$. The 7.1.2 Bed also includes `RC_Lts` and `RC_Rts`. See the [Bed layout table](../src/bed_layout.h) and the [Dolby Atmos Master ADM Profile v1.0, Table 10](https://developer.dolby.com/globalassets/documentation/technology/dolby_atmos_master_adm_profile_v1.0.pdf#page=10).

For programmes with per-object binaural commands, the [trajectory builder](../src/adm_tracks.cpp) processes every block of each scene update. Otherwise, it retains the original first-block rule. The helper `audio::object_indices` skips LFE and LFE2 declarations. In a purely dynamic scene with no declared LFE, the first object still uses plane 1. For a Bed-only input programme, each non-LFE channel becomes a stationary object at its [fixed coordinates](../../../core/foundation/bed_channels.h).

Positions follow the [common coordinate mapping](../../../docs/object-audio.en.md#coordinates). ADM sets the height of a dynamic object to zero if elevation is disabled or the height is negative. For active objects, the linear gain is `gain_q / 4096`. Size and divergence are normalized by 32767. Inactive objects retain their position with gain set to zero. These attributes remain in the metadata and leave the stored PCM unchanged.

The first state applies from sample 0. For later positions the exporter adds the frame start, outer offset, block offset, and object delay, then aligns the result to the 32-sample grid described in Section 5. The default `compact` mode writes target positions and interpolation lengths. The `dense64` mode expands trajectories at processing-block intervals. Both modes preserve PCM timing.

---

## 4. DAMF File Set

A DAMF master comprises a manifest and two companion files in the same directory, as described in [Dolby's overview of master file formats](https://professionalsupport.dolby.com/s/article/Overview-of-Dolby-Atmos-Master-File-Formats?language=en_US). Open the manifest to import the master.

| File | Contents |
|---|---|
| `song.atmos` | YAML manifest, format version 0.5.1. One home presentation, offset 0, 24 fps, and quoted relative filenames. |
| `song.atmos.audio` | CAF v1 containing 48 kHz signed big-endian 24-bit LPCM. Each packet holds one sample from each track with Bed channels first, followed by object tracks. |
| `song.atmos.metadata` | YAML events sorted by sample time and ID. The `sampleRate` is 48000. The `samplePos` field counts samples from the start of the programme, with the first state at 0. |

The manifest records `Dekophony` as `creationTool` and reads `creationToolVersion` from the [product version header](../../../include/dekophony_version.h). The DAMF format version is independent of the product version. The 24 fps setting governs timecode. Events and audio share a 48 kHz sample clock, so an event can fall between video frame boundaries.

Move the three files together. If either companion file is renamed, update the corresponding reference in the manifest.

### Physical Tracks and Event IDs

The order of `bedInstances[].channels` and `objects` determines the order of the audio columns. Each `events[].ID` refers to a manifest ID, which can differ from the CAF column index. The $R$ object IDs form a consecutive sequence starting at 10 for a 0.1 Bed or at $B$ for the other layouts. The table uses $R=15$.

| Bed | Bed IDs | Object IDs | First physical object track |
|---|---|---|---:|
| 0.1 | 3 (LFE), with `scBedConfiguration` set to `[3]` | 10–24 | 2 |
| 5.1 | 0–5 | 6–20 | 7 |
| 7.1 | 0–7 | 8–22 | 9 |
| 7.1.2 | 0–9 | 10–24 | 11 |

The 0.1 layout retains the reference implementation's sparse IDs. Its audio file contains exactly $R+1$ columns. Gaps in the ID sequence consume no audio space. The other layouts assign consecutive IDs in manifest order.

Every Bed track starts at unity gain (0 dB). Its PCM determines whether it is silent. LFE (ID 3) always carries `off`, including when it occupies the first physical track of a 0.1 Bed. The other Bed tracks use the same `binauralRenderMode` encoding as object tracks.

### Publishing the File Set

The [DAMF writer](../src/damf_writer.cpp) prepares all three files in a sibling directory with the suffix `.writing`. It publishes the audio first, followed by the metadata and then the manifest. When replacing an existing master, the writer temporarily retains the old files and attempts to restore them if a rename fails. The three operations are independent. A process interruption or storage failure can leave a partially updated set. If the staging directory remains, check it for recoverable files before removing it.

---

## 5. DAMF Object Events

The [event writer](../src/damf_metadata.cpp) calls `audio::object_indices(scene)` to skip LFE and LFE2 declarations and pairs the remaining declarations with PCM slots in order. The first snapshot establishes the initial state. Each block of a subsequent scene can update the objects. A missing scene holds the previous state. If a snapshot contains fewer than $M$ non-LFE declarations, the remaining slots keep their tracks and are marked inactive for that snapshot.

### Event Timing

Let $P_f$ denote the frame start, $W$ the outer offset, $U$ the block offset, and $D$ the object delay, all in samples per channel. The block offset $U$ already includes the scene element offset. For a spatial update, the exporter computes $s = P_f + W + U + D$. The [shared timing rule](../../../core/foundation/metadata_timing.h) rounds $s$ to the nearest 32-sample boundary, breaking ties toward the earlier boundary. Negative times are clamped to zero. The first snapshot starts at 0, and subsequent events must fall within the programme. The default JOC file task uses $D=1473$. The delay applies to metadata only.

**Worked example.** For $P_f=0$, $W=-17$, $U=80$, and $D=49$, the unaligned time is $s=112$. Both 96 and 128 are 16 samples away, so the event starts at 96. For a 64-sample position ramp, the event at 96 specifies the target and `rampLength=64`. The position reaches the target at 160. The grid applies only to the start time. The binaural routing boundaries in Section 1 retain their exact sample times.

### Event Fields

| Field | Mapping from the object frame |
|---|---|
| `active`, `gain` | `active` is the inverse of `not_active`. For a positive linear gain $g$ given by `gain_q / 4096`, the event stores $20\log_{10}g$ dB. Zero gain and inactive objects use `-inf`. Gain remains a metadata attribute. |
| `pos`, `elevation` | Positive axes point right, forward, and up. Fixed channels use programme labels. Dynamic coordinates use 62 horizontal intervals per axis and 15 vertical intervals per unit of height. Disabled elevation sets height to zero. With elevation enabled, DAMF preserves signed height. |
| `size`, `snap` | A point object has zero size. Isotropic size uses the first axis. Independent axis sizes reduce to their maximum. The result is divided by 32767 and clamped to the unit interval. The snap flag passes through unchanged. |
| `zones`, `importance` | Zone codes 0–5 map to `all`, `no back`, `no sides`, `center back`, `screen only`, and `surround only`, respectively. Other codes default to `all`. Priority is divided by 32767 and clamped to the unit interval. |
| `trimBypass` | The input declaration index selects an entry in the 16-element bypass table. When a new trim is present, out-of-range indices yield `false`. Otherwise the previous value holds. |
| `binauralRenderMode` | Off, Near, and Far map to `off`, `near`, and `far`. For Mid the exporter writes `undefined`, matching the output of Dolby Atmos Conversion Tool 2.1.2 for ADM mode 3. This version rejects the literal `mid`. |

Converting such a DAMF master back to ADM yields mode code 4 for `undefined`. The [MediaInfo mode table](https://github.com/MediaArea/MediaInfoLib/blob/master/Source/MediaInfo/Audio/File_DolbyAudioMetadata.cpp#L55-L64) labels this value `Not Indicated (Mid)`. The receiving application supplies the default, so the displayed mode can vary by application.

### Ramps and Representation Limits

A position-only change requires one event specifying the target coordinates and ramp duration. If the next target or the end of the programme interrupts the ramp, the writer interpolates the position at the elapsed time.

For gain or size changes, the writer approximates the ramp with events at the start, every 64 samples, and the endpoint. It interpolates gain in linear amplitude before converting to dB. For example, a 90-sample gain ramp starting at 224 produces events at 224, 288, and 314. Discrete attributes take effect at the start of the transition.

The exporter reduces per-axis sizes to a scalar and samples gain and size ramps at discrete times. It writes no separate DAMF event fields for divergence, the full programme trim, warp, or ISF basis matrices. These conventions apply to every Bed layout. Because ADM and DAMF use different fields and timing structures, compare the exported waveforms and their associated object states at corresponding sample times.

---

## 6. Import Compatibility and Scope of Verification

**Binaural modes.** In a single-track test with Dolby Atmos Conversion Tool 2.1.2, the first of eight DAMF events specified Near and the remaining seven specified Far. The converted ADM retained one track for that object and only the Near setting. With separate tracks per mode, both conversion directions preserved the track counts of 5.1 masters containing 43 or 80 object tracks. Off, Near, and Far retained their respective modes. Mid became `undefined` in DAMF and code 4 on conversion back to ADM.

**Track limits.** The [Dolby Atmos Master ADM Profile v1.1, Section 2.1](https://studylib.net/doc/26266123/dolby-atmos-master-adm-profile-v1.1) limits a master to 118 dynamic objects and 128 PCM tracks. Dolby Atmos Conversion Tool 2.1.2 converted both ADM BWF and DAMF masters with 118 objects and rejected both formats at 119, even with a 5.1 Bed and fewer than 128 total tracks. The DAMF writer adopts this compatibility limit. These limits apply only to master export.

**Bed layouts.** AtmosInfo 1.1 recognized DAMF masters with all four Bed layouts, and Dolby Atmos Conversion Tool 2.1.2 converted each to ADM BWF. A round trip with a 0.1 Bed preserved LFE and all 15 objects. Support for 0.1 in these two readers does not establish compatibility with every renderer or digital audio workstation. Select 5.1 or a larger Bed if the receiving application requires it.

**ADM validation.** Masters with all three ADM Bed layouts use the programme name `Atmos_Master`. Dolby Atmos Conversion Tool 2.1.2 converted all three to DAMF. DBMD segment 9 identifies `Dekophony` as the creation tool. This version of the conversion tool still reports a DBMD origin validation error, and `atmos_info` from Dolby Encoding Engine 6.5.4 rejects direct import under strict validation. Changing the Bed layout does not resolve the validation error.

**File paths.** The exporter accepts UTF-8 paths. In the file path tests, both Dolby command-line tools failed to open a manifest whose path contained Chinese characters. Use ASCII-only paths for the manifest and both companion files with these versions.
