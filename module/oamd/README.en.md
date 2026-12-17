# OAMD Parser

[中文](README.md) · [Public header](include/oamd_parser.h) · [Standalone tests](tests/test_oamd_metadata.cpp) · [EMDF Parser](../emdf/README.en.md)

`oamd_parser` decodes a single complete ID11 payload and expands programme declarations, Bed labels, object render attributes, time blocks, and programme trim into [`audio::Scene`](../../docs/object-audio.en.md). It handles metadata only—allocating no PCM, inferring no decoding delay, and selecting no renderer. Callers extract the ID11 bytes from [EMDF](../emdf/README.en.md#offsets-and-lengths), preserve the outer sample offset, and align PCM externally.

## Standalone build

Requires CMake 3.20+ and a C++20 compiler. Run from the repository root:

```sh
cmake -S module/oamd -B build/oamd -DCMAKE_BUILD_TYPE=Release
cmake --build build/oamd --config Release
ctest --test-dir build/oamd -C Release --output-on-failure
```

## ID11 parsing example

Link CMake target `oamd_parser` and pass the ID11 byte buffer and length to [`parse_id11_state`](include/oamd_parser.h):

```cpp
#include "oamd_parser.h"

dekophony::Status read_scene(const std::uint8_t* payload, std::size_t size,
                             dekophony::audio::Scene& scene) {
    dekophony::oamd::OamdUpdate update;
    auto status = dekophony::oamd::parse_id11_state(payload, size, &update);
    if (status.ok()) { scene = update.frame_state; }
    return status;
}
```

## Entry points and scope

| Function | Output | Intended use |
|---|---|---|
| `parse_id11_state` | `OamdUpdate::frame_state` with declarations, objects, and all time blocks | Reconstruction and multi-block scene consumers |
| `parse_id11` | Legacy position-slot update view | Compatibility callers limited to 1 block and at most 16 slots |
| `parse_id11_verbose` | Legacy view plus `ParseTrace` | Inspecting element counts, bit offsets, and Bed declarations |
| `parse_id11_bed_assignments` | `BedAssignment` list | Inspecting programme-header Bed channel assignments only |
| `parse_trim` | `ProgramTrim` and presence flag | Callers needing programme calibration parameters only |

## Scene data and time offsets

Always check [`Status`](../../include/dekophony/status.h) before consuming outputs; discard partial outputs on failure and inspect error code, stage, and message. After `parse_id11_state` succeeds, `frame_state` owns the expanded [`audio::Scene`](../../docs/object-audio.en.md). Object indices and block indices are orthogonal: object `i`'s state at block `b` is `objects[i].blocks[b].render`, while shared timing resides in `blocks[b]`.

The parser already folds the OAMD element offset `sample_offset` into each `block_offset_samples`. When populating an `ObjectAudioFrame`, copy `frame_state` into `metadata` and place the [EMDF directory's `Payload::sample_offset`](../emdf/README.en.md#offsets-and-lengths) into `outer_offset` (independent of container or payload bit alignment). See [Object audio](../../docs/object-audio.en.md) for per-consumer scheduling examples.

Programme declarations define how objects map to Bed labels and LFE; declaration array indices do not equal PCM plane indices directly. `has_trim` indicates whether the payload carried fresh programme trim; when false, retain the previous valid trim. In legacy slot views, negative coordinate codes act as "unchanged" sentinels, whereas full `Scene` states permit signed negative `qz` elevations and must not apply legacy sentinel rules. The parser initializes Bed, ISF, and inactive items at room center `(16384, 16384, 0)`, whereas default-constructed `ObjectRenderState{}` starts at front center `(16384, 0, 0)`.

See [JOC Rebuilder mathematics §11](../joc_rebuilder/docs/joc-rebuilder-math.en.md) for offset, scheduling, coordinate, and gain formulas. Speaker layouts, ISF matrices, and headphone models are maintained by their respective renderers.
