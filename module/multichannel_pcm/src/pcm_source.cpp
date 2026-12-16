#include "dekophony/multichannel_pcm.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "foundation/stages.h"

namespace dekophony::multichannel {
namespace {

Status invalid(const char* message) {
    return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kMultichannelPcm, message);
}

bool is_normalized_position(const Position& p) {
    return std::abs(p.x) <= 1 && std::abs(p.y) <= 1 && std::abs(p.z) <= 1;
}

std::int32_t quantize_position_q15(double value) {
    return static_cast<std::int32_t>(std::clamp(std::lround(value * 32768), -32767L, 32767L));
}

}  // namespace

Status PcmSource::open(const Options& options) {
    const auto* layout = find_layout(options.layout, options.channels);
    if (!layout) { return invalid("unsupported or mismatched PCM layout"); }
    if (options.sample_rate != audio::kSampleRate) { return invalid("PCM input must be 48 kHz"); }
    const double gain = std::pow(10.0, options.gain_db / 20.0);
    if (!std::isfinite(options.gain_db) || !std::isfinite(gain) ||
        gain > std::numeric_limits<float>::max()) {
        return invalid("invalid PCM gain");
    }
    const auto channels = layout->channels;
    const auto objects = std::count_if(channels.begin(), channels.end(),
                                       [](const Channel& ch) { return !ch.lfe; });
    if (!options.positions.empty() &&
        (options.positions.size() != static_cast<std::size_t>(objects) ||
         !std::all_of(options.positions.begin(), options.positions.end(), is_normalized_position))) {
        return invalid("expected one position in [-1,1] per non-LFE channel");
    }

    layout_ = layout;
    gain_ = static_cast<float>(gain);
    scene_ = {};
    scene_.block_count = 1;
    scene_.blocks.emplace_back();  // fixed from sample zero, no ramp
    scene_.object_count = static_cast<std::uint32_t>(channels.size());
    scene_.objects.resize(channels.size());
    auto& program = scene_.program;
    program.dynamic_object_only = true;
    program.content_dynamic = true;
    program.num_dynamic_objects = static_cast<std::int32_t>(objects);
    program.lfe_present = static_cast<std::size_t>(objects) != channels.size();
    if (program.lfe_present) {
        program.num_bed_objects = 1;
        program.bed_labels = {audio::BedChannel::kLfe};
        scene_.objects[0].kind = audio::ObjectKind::kBed;
        scene_.objects[0].blocks.emplace_back();
    }

    // The same non-LFE ordering determines both PCM planes and declarations.
    plane_by_channel_.clear();
    std::uint32_t object = 0;
    for (const auto& channel : channels) {
        if (channel.lfe) {
            plane_by_channel_.push_back(0);
            continue;
        }
        const auto& p = options.positions.empty() ? channel.position : options.positions[object];
        auto& element = scene_.objects[program.num_bed_objects + object];
        auto& render = element.blocks.emplace_back().render;
        render.qx = quantize_position_q15((p.x + 1) / 2);
        render.qy = quantize_position_q15((1 - p.y) / 2);
        render.qz = quantize_position_q15(p.z);
        plane_by_channel_.push_back(++object);
    }
    reset();
    return Status::success();
}

void PcmSource::reset() {
    pending_.clear();
    read_offset_ = 0;
    pts_ = 0;
    finished_ = false;
}

Status PcmSource::push(std::span<const float> interleaved) {
    if (!layout_ || finished_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kMultichannelPcm, "PCM input is not open");
    }
    if (interleaved.size() % plane_by_channel_.size()) {
        return invalid("incomplete interleaved PCM sample group");
    }
    pending_.insert(pending_.end(), interleaved.begin(), interleaved.end());
    return Status::success();
}

Status PcmSource::finish() {
    if (!layout_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kMultichannelPcm, "PCM input is not open");
    }
    finished_ = true;
    return Status::success();
}

bool PcmSource::ready() const {
    const auto available = pending_.size() - read_offset_;
    return layout_ && available &&
           (finished_ || available >= audio::kFrameSamples * plane_by_channel_.size());
}

Status PcmSource::pull(audio::ObjectAudioFrame& output) {
    if (!ready()) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kMultichannelPcm, "no PCM frame ready");
    }
    const std::size_t channels = plane_by_channel_.size();
    const auto count = std::min<std::size_t>(audio::kFrameSamples,
                                             (pending_.size() - read_offset_) / channels);
    output.sample_rate = audio::kSampleRate;
    output.pts_samples = pts_;
    output.frame_samples = static_cast<std::uint32_t>(count);
    output.object_count = static_cast<std::uint32_t>(scene_.program.num_dynamic_objects);
    output.outer_offset = 0;
    output.object_delay_samples = 0;
    output.metadata.reset();
    if (pts_ == 0) { output.metadata = scene_; }
    output.pcm_planar.assign((output.object_count + 1) * count, 0.0f);
    const auto* source = pending_.data() + read_offset_;
    for (std::size_t c = 0; c < channels; ++c) {
        auto* plane = output.pcm_planar.data() + plane_by_channel_[c] * count;
        for (std::size_t n = 0; n < count; ++n) {
            plane[n] = source[n * channels + c] * gain_;
        }
    }
    pts_ += count;
    read_offset_ += count * channels;
    if (read_offset_ == pending_.size()) {
        pending_.clear();
        read_offset_ = 0;
    } else if (read_offset_ >= pending_.size() / 2) {
        pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(read_offset_));
        read_offset_ = 0;
    }
    return Status::success();
}

}  // namespace dekophony::multichannel
