#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::rebuild {

// Read-only diagnostics for the file frontend. Each input is one syncframe.
// An absent ID11/ID14 pair yields an empty result. Ambiguity is an error.
// inspect_metadata uses the single-block ID11 view. Reconstruction supports multiple blocks.
struct MetadataSummary {
    std::uint32_t payload_count;
    std::uint32_t object_count;
    std::uint32_t oamd_object_count;
    double clipgain;
};

Status inspect_metadata(std::span<const std::uint8_t> bytes, std::uint64_t frame_index,
                        std::optional<MetadataSummary>& summary);

// Best effort, including full multi-block scenes. Missing/invalid trim is skipped.
std::optional<audio::ProgramTrim> probe_trim(std::span<const std::uint8_t> bytes);

struct BedDescription {
    const char* name;  // static name or "custom"
    unsigned channels; // non-LFE objects
};
std::optional<BedDescription> describe_bed(const audio::ProgramState& program);

}  // namespace dekophony::rebuild
