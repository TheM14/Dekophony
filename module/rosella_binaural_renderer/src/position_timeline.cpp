#include "position_timeline.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "foundation/bed_channels.h"
#include "foundation/geometry.h"
#include "foundation/metadata_timing.h"

namespace dekophony::timeline {

namespace {

Status timeline_fail(dekophony_error code, const std::string& message) {
    return Status::fail(code, stage::kOamd, message);
}

}  // namespace

Status BinauralModeTrack::append(std::int64_t sample, audio::BinauralMode mode) {
    if (!pending_.empty()) {
        if (sample < pending_.back().sample) {
            return timeline_fail(DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT,
                                 "non-monotonic binaural mode commands");
        }
        if (sample == pending_.back().sample) {
            pending_.back().mode = mode;
            return Status::success();
        }
    }
    pending_.push_back({sample, mode});
    return Status::success();
}

std::optional<audio::BinauralMode> BinauralModeTrack::at(std::int64_t sample, std::int64_t& end) {
    while (!pending_.empty() && pending_.front().sample <= sample) {
        current_ = pending_.front().mode;
        pending_.pop_front();
    }
    if (!pending_.empty()) { end = std::min(end, pending_.front().sample); }
    return current_;
}

void ObjectPositionTrack::set_initial(const double position[3]) {
    for (int i = 0; i < 3; ++i) {
        initial_[i] = position[i];
        last_target_[i] = position[i];
    }
}

Status ObjectPositionTrack::append(std::int64_t start_sample, std::int64_t duration_samples,
                                   const double target[3], int object_index) {
    if (start_sample < 0 || duration_samples < 0) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOamd,
                            "position transition timing must be non-negative");
    }
    if (!transitions_.empty()) {
        const PositionTransition& previous = transitions_.back();
        if (start_sample < previous.end_sample()) {
            return timeline_fail(
                DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT,
                "overlapping_binaural_position_ramps: object " + std::to_string(object_index) +
                    " has a new position update at sample " + std::to_string(start_sample) +
                    " before the previous ramp ends at " + std::to_string(previous.end_sample()));
        }
        if (start_sample == previous.start_sample && previous.duration_samples == 0) {
            PositionTransition replacement;
            replacement.start_sample = start_sample;
            replacement.duration_samples = duration_samples;
            std::memcpy(replacement.origin, previous.origin, sizeof(replacement.origin));
            std::memcpy(replacement.target, target, sizeof(replacement.target));
            transitions_.back() = replacement;
            std::memcpy(last_target_, target, sizeof(last_target_));
            return Status::success();
        }
    }
    PositionTransition transition;
    transition.start_sample = start_sample;
    transition.duration_samples = duration_samples;
    std::memcpy(transition.origin, last_target_, sizeof(transition.origin));
    std::memcpy(transition.target, target, sizeof(transition.target));
    transitions_.push_back(transition);
    std::memcpy(last_target_, target, sizeof(last_target_));
    return Status::success();
}

Status ObjectPositionTrack::position_at(std::int64_t sample, double out[3]) {
    if (sample < last_query_sample_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOamd,
                            "binaural metadata positions must be queried monotonically");
    }
    last_query_sample_ = sample;
    while (cursor_ < transitions_.size()) {
        const PositionTransition& transition = transitions_[cursor_];
        if (sample < transition.end_sample()) {
            break;
        }
        std::memcpy(initial_, transition.target, sizeof(initial_));
        ++cursor_;
    }
    if (cursor_ >= transitions_.size()) {
        std::memcpy(out, initial_, sizeof(initial_));
        return Status::success();
    }
    const PositionTransition& transition = transitions_[cursor_];
    if (sample < transition.start_sample) {
        std::memcpy(out, initial_, sizeof(initial_));
        return Status::success();
    }
    if (transition.duration_samples == 0) {
        std::memcpy(out, transition.target, sizeof(transition.target));
        return Status::success();
    }
    const double amount =
        static_cast<double>(sample - transition.start_sample) /
        static_cast<double>(transition.duration_samples);
    for (int i = 0; i < 3; ++i) {
        out[i] = transition.origin[i] + (transition.target[i] - transition.origin[i]) * amount;
    }
    return Status::success();
}

OamdPositionTimeline::OamdPositionTimeline(int object_count)
    : object_count_(std::max(object_count, 1)) {
    const std::size_t count = static_cast<std::size_t>(object_count_);
    tracks_.resize(count);
    modes_.resize(count);
    previous_targets_.resize(count);
    has_previous_.assign(count, false);
    targets_.resize(count, {-1.0, 1.0, 0.0});
}

void OamdPositionTimeline::ensure_tracks(int count) {
    const int requested = std::max(count, 1);
    if (requested <= object_count_) {
        return;
    }
    const std::size_t size = static_cast<std::size_t>(requested);
    object_count_ = requested;
    tracks_.resize(size);
    modes_.resize(size);
    previous_targets_.resize(size);
    has_previous_.resize(size, false);
    targets_.resize(size, {-1.0, 1.0, 0.0});
}

void OamdPositionTimeline::reset() {
    targets_.assign(tracks_.size(), {-1.0, 1.0, 0.0});
    for (int index = 0; index < object_count_; ++index) {
        tracks_[static_cast<std::size_t>(index)] = ObjectPositionTrack();
        modes_[static_cast<std::size_t>(index)] = BinauralModeTrack();
        has_previous_[static_cast<std::size_t>(index)] = false;
        previous_targets_[static_cast<std::size_t>(index)] = {0.0, 0.0, 0.0};
    }
    initialized_ = false;
    payload_count_ = 0;
    transition_count_ = 0;
    last_coded_event_sample_ = -1;
}

void OamdPositionTimeline::apply_block(const audio::Scene& state,
                                       const std::vector<std::uint32_t>& indices,
                                       std::uint32_t block_index) {
    const auto& program = state.program;
    for (std::size_t track = 0; track < indices.size(); ++track) {
        const auto index = indices[track];
        const auto& object = state.objects[index];
        auto& xyz = targets_[track];
        if (object.kind == audio::ObjectKind::kBed && !program.content_dynamic &&
            !program.content_isf && index < program.bed_labels.size()) {
            bed::bed_channel_adm_position(program.bed_labels[index], xyz.data());
        }
        if (object.kind != audio::ObjectKind::kDynamic || block_index >= object.blocks.size()) {
            continue;
        }
        const auto& render = object.blocks[block_index].render;
        if (!render.not_active) {
            const int elevation = render.enable_elevation ? std::max(0, render.qz) : 0;
            geometry::q_to_adm_xyz(render.qx, render.qy, elevation, &xyz[0], &xyz[1], &xyz[2]);
        }
    }
}

Status OamdPositionTimeline::schedule(const std::vector<std::array<double, 3>>& targets,
                                      std::int64_t coded_event, std::int64_t ramp_samples,
                                      std::int64_t object_delay_samples,
                                      std::int64_t processed_sample) {
    if (coded_event < last_coded_event_sample_) {
        return timeline_fail(DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT,
                             "non_monotonic_binaural_updates: event sample " +
                                 std::to_string(coded_event) + " follows " +
                                 std::to_string(last_coded_event_sample_));
    }
    last_coded_event_sample_ = coded_event;

    if (!initialized_) {
        if (processed_sample > 0) {
            return timeline_fail(DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT,
                                 "late_initial_binaural_state: the first OAMD state arrived after "
                                 "sample " + std::to_string(processed_sample) +
                                     " had been processed, so sample 0 cannot be backfilled");
        }
        for (int index = 0; index < object_count_; ++index) {
            const std::size_t slot = static_cast<std::size_t>(index);
            tracks_[slot].set_initial(targets[slot].data());
            previous_targets_[slot] = targets[slot];
            has_previous_[slot] = true;
        }
        initialized_ = true;
        return Status::success();
    }

    const std::int64_t effective_ramp = std::max<std::int64_t>(0, ramp_samples);
    const std::int64_t transition_start =
        timing::align_metadata_sample(coded_event + object_delay_samples);
    for (int index = 0; index < object_count_; ++index) {
        const std::size_t slot = static_cast<std::size_t>(index);
        const bool changed =
            !has_previous_[slot] ||
            std::memcmp(previous_targets_[slot].data(), targets[slot].data(),
                        sizeof(targets[slot])) != 0;
        if (!changed) {
            continue;
        }
        const Status status =
            tracks_[slot].append(transition_start, effective_ramp, targets[slot].data(),
                                 index + 1);
        if (!status.ok()) {
            return status;
        }
        previous_targets_[slot] = targets[slot];
        has_previous_[slot] = true;
        ++transition_count_;
    }
    return Status::success();
}

Status OamdPositionTimeline::submit_update(const audio::Scene& state,
                                           std::int64_t frame_start_sample,
                                           std::int64_t outer_sample_offset,
                                           std::int64_t object_delay_samples,
                                           std::int64_t processed_sample) {
    if (frame_start_sample < 0 || outer_sample_offset < 0 || object_delay_samples < 0) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOamd,
                            "OAMD frame, outer offset and object delay must be non-negative");
    }
    const auto indices = audio::object_indices(state);
    const auto count = indices.size();
    if (count > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return timeline_fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "too many position tracks");
    }
    ensure_tracks(static_cast<int>(count));
    const std::uint32_t block_count =
        state.blocks.empty() ? 1u : static_cast<std::uint32_t>(state.blocks.size());
    for (std::uint32_t block = 0; block < block_count; ++block) {
        apply_block(state, indices, block);
        std::int64_t block_offset = 0;
        std::int64_t ramp_samples = 0;
        if (block < state.blocks.size()) {
            block_offset = static_cast<std::int64_t>(state.blocks[block].block_offset_samples);
            ramp_samples = static_cast<std::int64_t>(state.blocks[block].ramp_duration_samples);
        }
        // Reserve space for rounding, the ramp end and both unsigned block fields.
        const auto limit = std::numeric_limits<std::int64_t>::max() -
                           timing::kMetadataBlockSamples - block_offset - ramp_samples;
        if (object_delay_samples > limit || outer_sample_offset > limit - object_delay_samples ||
            frame_start_sample > limit - object_delay_samples - outer_sample_offset) {
            return timeline_fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "position timing exceeds the sample clock");
        }
        const std::int64_t coded_event =
            frame_start_sample + outer_sample_offset + block_offset;
        // A coded initial value covers transform pre-roll. Later commands are
        // exact input PCM boundaries, independent of the position grid.
        const auto sample = timing::binaural_command_sample(coded_event, object_delay_samples);
        for (std::size_t i = 0; i < indices.size(); ++i) {
            const auto& blocks = state.objects[indices[i]].blocks;
            if (block >= blocks.size()) { continue; }
            const auto mode = blocks[block].render.binaural_mode;
            if (mode) {
                const auto result = modes_[i].append(sample, *mode);
                if (!result.ok()) { return result; }
            }
        }
        const Status status = schedule(targets_, coded_event, ramp_samples,
                                       object_delay_samples, processed_sample);
        if (!status.ok()) {
            return status;
        }
    }
    ++payload_count_;
    return Status::success();
}

Status OamdPositionTimeline::positions_at(std::int64_t sample, double* positions,
                                          int count) {
    if (positions == nullptr || count < 0) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOamd,
                            "binaural positions need a non-negative count and a buffer");
    }
    if (count > object_count_) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOamd,
                            "binaural positions requested " + std::to_string(count) +
                                " objects but the timeline tracks " +
                                std::to_string(object_count_));
    }
    for (int index = 0; index < count; ++index) {
        const Status status = tracks_[static_cast<std::size_t>(index)].position_at(
            sample, positions + static_cast<std::size_t>(index) * 3u);
        if (!status.ok()) {
            return status;
        }
    }
    return Status::success();
}

}  // namespace dekophony::timeline
