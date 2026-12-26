#include "adm_tracks.h"

#include <algorithm>
#include <cmath>

#include "foundation/bed_channels.h"
#include "foundation/geometry.h"
#include "foundation/metadata_timing.h"

namespace dekophony::atmos::adm {

namespace {

struct Point {
    std::int64_t sample = 0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    std::int64_t interpolation_samples = 0;
    ObjectMetadata meta;
};

bool same_meta(const ObjectMetadata& left, const ObjectMetadata& right) {
    return left.gain == right.gain && left.size[0] == right.size[0] &&
           left.size[1] == right.size[1] && left.size[2] == right.size[2] &&
           left.divergence == right.divergence && left.snap == right.snap;
}

// otherwise (the reference drops silently).
void append_point(std::vector<Point>* points, std::int64_t sample, double x, double y, double z,
                  std::int64_t interpolation_samples, const ObjectMetadata& meta) {
    if (!points->empty() && sample == points->back().sample) {
        points->back() = Point{sample, x, y, z, interpolation_samples, meta};
    } else if (points->empty() || sample > points->back().sample) {
        points->push_back(Point{sample, x, y, z, interpolation_samples, meta});
    }
}

void lerp(double ax, double ay, double az, double bx, double by, double bz, double amount,
          double* x, double* y, double* z) {
    *x = ax + (bx - ax) * amount;
    *y = ay + (by - ay) * amount;
    *z = az + (bz - az) * amount;
}

void points_to_blocks(const std::vector<Point>& points, std::int64_t total_samples,
                      std::vector<Keyframe>* out) {
    for (std::size_t index = 0; index < points.size(); ++index) {
        const Point& point = points[index];
        const std::int64_t end =
            (index + 1 < points.size()) ? points[index + 1].sample : total_samples;
        const std::int64_t duration = std::max<std::int64_t>(0, end - point.sample);
        if (duration == 0) {
            continue;
        }
        Keyframe keyframe;
        keyframe.rtime_samples = point.sample;
        keyframe.x = point.x;
        keyframe.y = point.y;
        keyframe.z = point.z;
        keyframe.duration_samples = duration;
        keyframe.interpolation_samples = std::min(point.interpolation_samples, duration);
        keyframe.meta = point.meta;
        out->push_back(keyframe);
    }
}

Status non_monotonic(const char* name, const char* message, int object_index, std::int64_t sample,
                     std::int64_t previous_sample) {
    return Status::fail(DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT, stage::kOamd,
                        std::string(name) + ": " + message + " (object " +
                            std::to_string(object_index) + ", sample " + std::to_string(sample) +
                            ", previous " + std::to_string(previous_sample) + ")");
}

Status expand_compact(const std::vector<OamdEvent>& events, std::int64_t total_samples,
                      std::int64_t update_block_samples, int object_index, std::vector<Keyframe>* out) {
    out->clear();
    if (events.empty()) {
        Keyframe keyframe;
        keyframe.rtime_samples = 0;
        keyframe.duration_samples = total_samples;
        keyframe.interpolation_samples = 0;
        keyframe.x = 0.0;
        keyframe.y = 0.0;
        keyframe.z = 0.0;
        out->push_back(keyframe);
        return Status::success();
    }

    std::vector<Point> points;
    double current[3] = {events[0].x, events[0].y, events[0].z};
    ObjectMetadata current_meta = events[0].meta;
    append_point(&points, 0, current[0], current[1], current[2], 0, current_meta);

    for (std::size_t index = 1; index < events.size(); ++index) {
        const OamdEvent& event = events[index];
        const std::int64_t event_start = timing::align_metadata_sample(
            event.sample, update_block_samples);
        if (event_start >= total_samples) {
            break;
        }
        const std::int64_t ramp = std::max<std::int64_t>(0, event.ramp_samples);
        const std::int64_t block_start = event_start;
        if (block_start >= total_samples) {
            break;
        }
        const std::int64_t ramp_end = block_start + ramp;

        if (block_start < points.back().sample) {
            return non_monotonic("non_monotonic_compact_position_updates",
                                 "compact object position update moved backwards", object_index,
                                 block_start, points.back().sample);
        }
        if (index + 1 < events.size()) {
            const std::int64_t next_block_start = timing::align_metadata_sample(
                events[index + 1].sample, update_block_samples);
            if (next_block_start < ramp_end) {
                return non_monotonic("overlapping_compact_position_ramps",
                                     "a new position update arrived before the previous compact "
                                     "ramp finished",
                                     object_index, block_start, ramp_end);
            }
        }

        double target[3] = {event.x, event.y, event.z};
        std::int64_t interpolation = ramp;
        const std::int64_t available = total_samples - block_start;
        if (ramp > available) {
            const double amount = static_cast<double>(available) / static_cast<double>(ramp);
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
            lerp(current[0], current[1], current[2], event.x, event.y, event.z, amount, &x, &y, &z);
            target[0] = x;
            target[1] = y;
            target[2] = z;
            interpolation = available;
        }
        append_point(&points, block_start, target[0], target[1], target[2], interpolation,
                     event.meta);
        current[0] = event.x;
        current[1] = event.y;
        current[2] = event.z;
        current_meta = event.meta;
    }

    points_to_blocks(points, total_samples, out);
    return Status::success();
}

Status expand_dense64(const std::vector<OamdEvent>& events, std::int64_t total_samples,
                      std::int64_t update_block_samples, int object_index, std::vector<Keyframe>* out) {
    out->clear();
    if (events.empty()) {
        Keyframe keyframe;
        keyframe.duration_samples = total_samples;
        out->push_back(keyframe);
        return Status::success();
    }

    std::vector<Point> points;
    double current[3] = {events[0].x, events[0].y, events[0].z};
    ObjectMetadata current_meta = events[0].meta;
    append_point(&points, 0, current[0], current[1], current[2], 0, current_meta);

    for (std::size_t index = 1; index < events.size(); ++index) {
        const OamdEvent& event = events[index];
        const std::int64_t start =
            timing::align_metadata_sample(event.sample, update_block_samples);
        if (start >= total_samples) {
            break;
        }
        if (start < points.back().sample) {
            return non_monotonic("non_monotonic_position_updates",
                                 "object position update moved backwards", object_index, start,
                                 points.back().sample);
        }
        if (start > points.back().sample) {
            append_point(&points, start, current[0], current[1], current[2], 0, current_meta);
        }
        const std::int64_t ramp = std::max<std::int64_t>(0, event.ramp_samples);
        if (ramp == 0) {
            append_point(&points, start, event.x, event.y, event.z, 0, event.meta);
            current[0] = event.x;
            current[1] = event.y;
            current[2] = event.z;
            current_meta = event.meta;
            continue;
        }
        const std::int64_t steps = (ramp + update_block_samples - 1) / update_block_samples;
        const std::int64_t end = start + steps * update_block_samples;
        if (index + 1 < events.size()) {
            const std::int64_t next_start = timing::align_metadata_sample(
                events[index + 1].sample, update_block_samples);
            if (next_start < end) {
                return non_monotonic("overlapping_position_ramps",
                                     "a new position update arrived before the previous ramp "
                                     "finished",
                                     object_index, start, end);
            }
        }
        std::int64_t future = ramp;
        std::int64_t elapsed = 0;
        double position[3] = {current[0], current[1], current[2]};
        while (future > 0) {
            const double amount =
                std::min(static_cast<double>(update_block_samples) / static_cast<double>(future),
                         1.0);
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
            lerp(position[0], position[1], position[2], event.x, event.y, event.z, amount, &x, &y,
                 &z);
            position[0] = x;
            position[1] = y;
            position[2] = z;
            elapsed += update_block_samples;
            const std::int64_t sample = start + elapsed;
            if (sample >= total_samples) {
                break;
            }
            append_point(&points, sample, position[0], position[1], position[2],
                         update_block_samples, event.meta);
            future -= update_block_samples;
        }
        current[0] = event.x;
        current[1] = event.y;
        current[2] = event.z;
        current_meta = event.meta;
    }

    points_to_blocks(points, total_samples, out);
    return Status::success();
}

}  // namespace

void TrajectoryBuilder::read_fixed_bed(const audio::ProgramState& program) {
    const auto mask = bed::channel_mask(program);
    if (!mask) { return; }
    bed_seen_ = true;
    if (!program.content_bed || program.content_isf || program.content_dynamic) { return; }
    const auto channels = bed::object_channels(mask);
    for (std::size_t i = 0; i < channels.size() && i < slots_.size(); ++i) {
        slots_[i].fixed = bed::bed_channel_adm_position(channels[i], slots_[i].fixed_xyz);
    }
}

void TrajectoryBuilder::submit_frame(const audio::ObjectAudioFrameView& frame) {
    if (slots_.empty()) { slots_.resize(frame.object_count); }
    std::int64_t event_sample = static_cast<std::int64_t>(frame.pts_samples) + frame.object_delay_samples;
    std::int64_t ramp_samples = 0;
    const auto* scene = frame.metadata ? &*frame.metadata : nullptr;
    std::vector<std::uint32_t> indices;
    if (scene) {
        if (!bed_seen_) { read_fixed_bed(scene->program); }
        indices = audio::object_indices(*scene);
        event_sample += frame.outer_offset;
        if (!scene->blocks.empty()) {
            event_sample += scene->blocks[0].block_offset_samples;
            ramp_samples = scene->blocks[0].ramp_duration_samples;
        }
    }
    for (std::size_t slot = 0; slot < slots_.size(); ++slot) {
        auto& state = slots_[slot];
        if (state.fixed) {
            continue;  // 固定 bed 声道：位置由布局给出，不跟 OAMD 更新
        }
        auto& meta = state.meta;
        // OAMD block 0 对动态对象显式携带 gain/size/snap；divergence 只在扩展
        // 元素里出现，缺失时按 0 处理，与 speaker 渲染器的逐 payload 语义一致。
        if (scene && slot < indices.size()) {
            const auto& element = scene->objects[indices[slot]];
            if (!element.blocks.empty() && element.kind == audio::ObjectKind::kDynamic) {
                const auto& render = element.blocks[0].render;
                if (render.not_active) {
                    meta.gain = 0.0;
                } else {
                    // Preserve the ADM position hold and its nonnegative elevation.
                    state.q[0] = static_cast<std::int16_t>(render.qx);
                    state.q[1] = static_cast<std::int16_t>(render.qy);
                    state.q[2] = static_cast<std::int16_t>(
                        render.enable_elevation && render.qz > 0 ? render.qz : 0);
                    meta.gain = static_cast<double>(render.gain_q) / 4096.0;
                    if (render.size_mode == 1u || render.size_mode == 2u) {
                        for (int axis = 0; axis < 3; ++axis) {
                            meta.size[axis] = std::min(
                                std::max(static_cast<double>(render.size_q[axis]) / 32767.0, 0.0),
                                1.0);
                        }
                    } else {
                        meta.size[0] = 0.0;
                        meta.size[1] = 0.0;
                        meta.size[2] = 0.0;
                    }
                    meta.divergence = static_cast<double>(render.divergence_q) / 32767.0;
                    meta.snap = render.snap;
                }
            }
        }
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        geometry::q_to_adm_xyz(state.q[0], state.q[1], state.q[2], &x, &y, &z);
        if (!state.events.empty()) {
            const auto& prev = state.events.back();
            if (prev.x == x && prev.y == y && prev.z == z && same_meta(prev.meta, meta)) { continue; }
        }
        state.events.push_back(OamdEvent{event_sample, x, y, z, ramp_samples, meta});
    }
}

Status TrajectoryBuilder::build(std::int64_t total_samples, TrajectoryMode mode,
                                std::vector<Track>* out) const {
    out->clear();
    out->reserve(slots_.size());
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const auto& state = slots_[i];
        const int object = static_cast<int>(i + 1);
        Track track;
        track.name = "JOC_Object_" + std::to_string(object);
        if (state.fixed) {
            Keyframe block;
            block.rtime_samples = 0;
            block.x = state.fixed_xyz[0];
            block.y = state.fixed_xyz[1];
            block.z = state.fixed_xyz[2];
            block.duration_samples = total_samples;
            block.interpolation_samples = 0;
            track.blocks.push_back(block);
            out->push_back(std::move(track));
            continue;
        }
        const auto expand = mode == TrajectoryMode::Compact ? expand_compact : expand_dense64;
        const auto status = expand(state.events, total_samples, timing::kMetadataBlockSamples,
                                   object, &track.blocks);
        if (!status.ok()) {
            return status;
        }
        out->push_back(std::move(track));
    }
    return Status::success();
}

}  // namespace dekophony::atmos::adm
