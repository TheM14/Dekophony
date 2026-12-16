// Port of src/oamd_tracks.py.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "adm_metadata.h"

namespace dekophony::atmos::adm {

struct OamdEvent {
    std::int64_t sample = 0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    std::int64_t ramp_samples = 0;
    ObjectMetadata meta;
};

// ADM uses the first block of each submitted scene and holds missing states.
class TrajectoryBuilder {
public:
    void submit_frame(const audio::ObjectAudioFrame& frame) { submit_frame(frame.view()); }
    void submit_frame(const audio::ObjectAudioFrameView& frame);
    Status build(std::int64_t total_samples, TrajectoryMode mode, std::vector<Track>* out) const;

private:
    void read_fixed_bed(const audio::ProgramState& program);

    std::vector<OamdEvent> events_[kObjectCount];
    std::int16_t q_[kObjectCount][3] = {};
    bool has_previous_[kObjectCount] = {};
    double previous_[kObjectCount][3] = {};
    ObjectMetadata meta_[kObjectCount];
    ObjectMetadata previous_meta_[kObjectCount];
    bool bed_seen_ = false;
    bool fixed_[kObjectCount] = {};
    double fixed_xyz_[kObjectCount][3] = {};
};

}  // namespace dekophony::atmos::adm
