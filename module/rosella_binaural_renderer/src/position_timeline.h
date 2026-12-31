// Port of src/binaural_metadata.py.

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "foundation/stages.h"
#include "dekophony/status.h"
#include "dekophony/object_audio.h"

namespace dekophony::timeline {

// Default for the legacy objects16 entry point.
inline constexpr int kTimelineObjects = 15;

struct PositionTransition {
    std::int64_t start_sample = 0;
    std::int64_t duration_samples = 0;
    double origin[3] = {};
    double target[3] = {};
    std::int64_t end_sample() const { return start_sample + duration_samples; }
};

// A discrete command changes only its own object's routing, never a position ramp.
class BinauralModeTrack {
public:
    Status append(std::int64_t sample, audio::BinauralMode mode);
    // Consume through sample and shorten the half-open interval to the next change.
    std::optional<audio::BinauralMode> at(std::int64_t sample, std::int64_t& end);

private:
    struct Command {
        std::int64_t sample;
        audio::BinauralMode mode;
    };
    std::deque<Command> pending_;
    std::optional<audio::BinauralMode> current_;
};

class ObjectPositionTrack {
public:
    void set_initial(const double position[3]);
    Status append(std::int64_t start_sample, std::int64_t duration_samples, const double target[3],
                  int object_index);
    // Monotonic queries only; out receives the interpolated position.
    Status position_at(std::int64_t sample, double out[3]);

    const std::vector<PositionTransition>& transitions() const { return transitions_; }

private:
    double initial_[3] = {};
    double last_target_[3] = {};
    std::vector<PositionTransition> transitions_;
    std::size_t cursor_ = 0;
    std::int64_t last_query_sample_ = -1;
};

class OamdPositionTimeline {
public:
    explicit OamdPositionTimeline(int object_count = kTimelineObjects);

    // Each scene block carries its own offset and ramp.
    Status submit_update(const audio::Scene& state, std::int64_t frame_start_sample,
                         std::int64_t outer_sample_offset, std::int64_t object_delay_samples,
                         std::int64_t processed_sample);

    // positions[count][3]; queries must be monotonically increasing.
    Status positions_at(std::int64_t sample, double* positions, int count);

    void reset();

    int object_count() const { return object_count_; }
    std::uint64_t payload_count() const { return payload_count_; }
    std::uint64_t transition_count() const { return transition_count_; }
    bool initialized() const { return initialized_; }

    const ObjectPositionTrack& track(int index) const { return tracks_[static_cast<std::size_t>(index)]; }
    BinauralModeTrack& modes(std::size_t index) { return modes_[index]; }

private:
    void ensure_tracks(int count);
    void apply_block(const audio::Scene& state, const std::vector<std::uint32_t>& indices,
                     std::uint32_t block_index);
    // Initialises from the first update or appends the changed transitions.
    Status schedule(const std::vector<std::array<double, 3>>& targets,
                    std::int64_t coded_event, std::int64_t ramp_samples,
                    std::int64_t object_delay_samples, std::int64_t processed_sample);

    int object_count_;
    std::vector<ObjectPositionTrack> tracks_;
    std::vector<BinauralModeTrack> modes_;
    bool initialized_ = false;
    std::vector<std::array<double, 3>> previous_targets_;
    std::vector<bool> has_previous_;
    std::vector<std::array<double, 3>> targets_;
    std::uint64_t payload_count_ = 0;
    std::uint64_t transition_count_ = 0;
    std::int64_t last_coded_event_sample_ = -1;
};

}  // namespace dekophony::timeline
