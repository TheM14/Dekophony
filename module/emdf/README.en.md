# EMDF Parser

[中文](README.md) · [Public header](include/emdf_parser.h) · [Standalone tests](tests/test_emdf_parser.cpp) · [OAMD Parser](../oamd/README.en.md)

`emdf_parser` locates EMDF containers within an arbitrary byte buffer, parses the container directory, and extracts individual payloads while preserving each payload's ID, bit offset, byte length, outer sample offset, and optional group ID. It does not interpret payload contents; pairing ID11 and ID14, rejecting nested candidates, and scoring multiple containers are handled by [JOC Rebuilder](../joc_rebuilder/src/bitstream/joc_container.cpp).

## Standalone build

Requires CMake 3.20+, a C++20 compiler, and the repository's public headers—no JOC Rebuilder or E-AC-3 Decoder dependency. Run from the repository root:

```sh
cmake -S module/emdf -B build/emdf -DCMAKE_BUILD_TYPE=Release
cmake --build build/emdf --config Release
ctest --test-dir build/emdf -C Release --output-on-failure
```

## Payload extraction example

Link CMake target `emdf_parser`. A container may begin at any bit alignment. The helper below extracts a payload by ID from a known starting bit in caller-owned memory `(data, size)`:

```cpp
#include "emdf_parser.h"

bool extract(const std::uint8_t* data, std::size_t size, std::size_t start_bit,
             std::uint8_t id, std::vector<std::uint8_t>& bytes) {
    dekophony::emdf::Container container;
    if (!dekophony::emdf::parse_at(data, size, start_bit, &container).ok()) { return false; }
    const auto* entry = container.find(id);
    return entry && dekophony::emdf::extract_payload_bytes(data, size, *entry, &bytes).ok();
}
```

## Parsing workflow

1. Call `marker_offsets(data, size, &offsets)` to locate sync word `0x5838` candidates in ascending bit order (skippable when the bit offset is already known).
2. Validate each candidate via `parse_at(data, size, start_bit, &container)`. Use the resulting directory only when `Status::ok()` is true, since `0x5838` can appear by chance inside payload data.
3. Look up entries with `container.find(id)` (returns `nullptr` if absent; valid while `container` remains alive and unmodified).
4. Call `extract_payload_bytes(data, size, *entry, &bytes)` with the **same** source buffer from step 2 to realign payload bits MSB-first into standalone bytes. Use `extract_container_bytes` to copy an entire validated container.

When the transport supplies fragment boundaries, use `parse_fragments(data, size, fragments, &container)` in step 2. Pass nonoverlapping `{start_bit, bits}` ranges in source order, beginning at the sync word. Their combined length must be a whole number of bytes. Directory offsets still refer to the original buffer. Keep the `fragments` list on each entry so the extraction functions can skip the gaps.

## Offsets and lengths

| Field | Unit and meaning |
|---|---|
| `Container::start_bit` | Starting bit offset within the source buffer (MSB of byte 0 is bit 0) |
| `Container::raw_size` | Total container length in bytes including sync word and length fields |
| `Container::payload_count` | Number of valid directory entries |
| `Payload::bit_offset`, `size` | Starting bit offset in source buffer and payload byte length |
| `Payload::sample_offset` | Outer timing offset in samples (default 0) |
| `Payload::has_group_id`, `group_id` | Group identifier used to correlate payloads only when explicitly flagged |

`bit_offset` locates raw payload bits while `sample_offset` positions events in time. When extracting an [ID11 OAMD scene](../oamd/README.en.md#scene-data-and-time-offsets), preserve `Payload::sample_offset` separately—the extracted payload bytes do not contain this outer field.

For example, if `start_bit == 3` and `bit_offset == 59`, payload bits begin at bit 3 of byte 7; raw byte copying from byte 7 would include three stray leading bits. Standalone tests verify all eight bit alignments.

The parser currently accepts containers with `version == 0`, `key_id == 0`, and at most 16 payloads ([`DEKOPHONY_MAX_EMDF_PAYLOADS`](../../include/dekophony_core.h)). Duplicate payload IDs, out-of-bounds lengths, or missing terminators fail with detailed [`Status`](../../include/dekophony/status.h) diagnostics.
