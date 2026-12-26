// Port of src/adm_atmos.py.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "foundation/stages.h"
#include "bed_layout.h"

namespace dekophony::atmos::adm {

// Per-block OAMD render metadata the ADM audioBlockFormat can express.
struct ObjectMetadata {
    double gain = 1.0;
    // OAMD order: width, depth, height (relative units 0..1).
    double size[3] = {0.0, 0.0, 0.0};
    double divergence = 0.0;
    bool snap = false;
};

struct Keyframe {
    std::int64_t rtime_samples = 0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    std::int64_t duration_samples = 0;
    std::int64_t interpolation_samples = 0;
    ObjectMetadata meta;
};

struct Track {
    std::string name;
    std::vector<Keyframe> blocks;
};

// HH:MM:SS.fffff with the reference's truncation + round-half-even carry.
std::string ts(double seconds);

// ``trim`` is the OAMD trim element of the programme; when it is present the
// AXML carries the Dolby master-file block (content info, trim records, warp
// mode) and the dbmd chunk carries the per-configuration records and the warp
// code.
std::string build_axml(const std::vector<Track>& tracks, double duration_sec, std::uint32_t rate,
                       const BedLayout& bed, const audio::ProgramTrim* trim = nullptr);

std::string build_chna(const MasterLayout& layout);

Status build_dbmd(const MasterLayout& master, BinauralMode mode, std::string* out,
                  const audio::ProgramTrim* trim = nullptr);

}  // namespace dekophony::atmos::adm
