#include "stream/stream.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "foundation/status.h"
#include "hrtf/jochrtf.h"
#include "hrtf/rosella_model.h"
#include "joc_bitstream/bed_layout_map.h"

namespace joc::stream {

namespace {

constexpr std::size_t kFrameSamples = JOC_FRAME_SAMPLES;

}  // namespace

Stream::~Stream() {
    if (speaker_.handle != nullptr) {
        ejoc_speaker_renderer_destroy(speaker_.handle);
        speaker_.handle = nullptr;
    }
}

void Stream::reset_state() {
    pending_metadata_.reset();
    bed_positions_ready_ = false;
    object_frame_ = {};
    bed_input_channels_ = 0;
    bed_pending_.clear();
    bed_read_offset_ = 0;
    pcm_input_ = {};
    objects_pending_.clear();
    objects_read_offset_ = 0;
    output_.clear();
    read_offset_ = 0;
    info_ = Info();
    info_.output_channels = output_channels_;
    if (speaker_.handle != nullptr) {
        ejoc_speaker_renderer_reset(speaker_.handle);
        speaker_.state.reset();
        if (speaker_.meta_configured) { speaker_.meta.reset(); }
        speaker_.meta_engaged = false;
        speaker_.output.clear();
        for (auto& fixed : speaker_.bed_override) { fixed = false; }
        speaker_.last_had_payload = false;
        // Back to the initial controls; the next trim element replaces them.
        speaker_.controls_ready = false;
    }
    if (binaural_ready_) {
        binaural_.reset();
    }
    if (rosella_ready_) {
        rosella_.reset();
    }
    rosella_pending_.clear();
    rosella_read_offset_ = 0;
}

Status Stream::create(const Config& config) {
    if (rebuilder_ != nullptr) {
        return Status::fail(JOC_ERR_STATE, stage::kRender, "stream already created");
    }
    config_ = config;
    if (config_.input > JOC_STREAM_IN_PCM_LAYOUT ||
        config_.output > JOC_STREAM_OUT_BINAURAL) {
        return Status::fail(JOC_ERR_INVALID_CONFIG, stage::kRender, "unknown stream kind");
    }
    if (config_.input == JOC_STREAM_IN_PCM_OBJECTS16 &&
        config_.output == JOC_STREAM_OUT_PCM_OBJECTS16) {
        return Status::fail(JOC_ERR_INVALID_CONFIG, stage::kRender,
                            "objects16 input with objects16 output would do nothing");
    }
    if (config_.input == JOC_STREAM_IN_PCM_LAYOUT && !config_.pcm_layout.empty() &&
        config_.pcm_layout != "auto" && !multichannel::find_layout(config_.pcm_layout)) {
        return Status::fail(JOC_ERR_INVALID_CONFIG, stage::kMultichannelPcm,
                            "unknown PCM layout: " + config_.pcm_layout);
    }

    if (config_.input == JOC_STREAM_IN_EAC3) {
        rebuilder_ = std::make_unique<rebuild::Rebuilder>();
        const auto status = rebuilder_->open({config_.gain_db, config_.native_threads,
                                               config_.object_delay_samples});
        if (!status.ok()) { return status; }
    }

    if (config_.output == JOC_STREAM_OUT_SPEAKER) {
        speaker_enabled_ = true;
        if (!speaker::layout_by_name(config_.layout.c_str(), &speaker_.layout)) {
            return Status::fail(JOC_ERR_LAYOUT_UNSUPPORTED, stage::kRender,
                                "unknown speaker layout: " + config_.layout);
        }
        speaker_.metadata_offset = config_.metadata_offset;
        speaker_.handle = ejoc_speaker_renderer_create(speaker_.layout.speaker_bitfield);
        if (speaker_.handle == nullptr) {
            return Status::fail(JOC_ERR_RENDER_FAILED, stage::kRender,
                                "cannot create the speaker renderer");
        }
        output_channels_ = speaker_.layout.channel_count;
    } else if (config_.output == JOC_STREAM_OUT_BINAURAL) {
        binaural_enabled_ = true;
        // The HRTF input precedence is joc_task_config's: a Rosella
        // .personalized_headphone wins over a SOFA that the library compiles, and
        // the compiled .jochrtf (hrtf_path) stays the fallback input.
        if (!config_.personalized_headphone_path.empty()) {
            hrtf::RosellaModel model;
            Status status =
                hrtf::load_personalized_headphone(config_.personalized_headphone_path, &model);
            hrtf::RosellaRenderOptions render_options;
            if (config_.binaural_mode == JOC_BINAURAL_NEAR) {
                render_options.profile = hrtf::RosellaProfile::Near;
            } else if (config_.binaural_mode == JOC_BINAURAL_FAR) {
                render_options.profile = hrtf::RosellaProfile::Far;
            }
            render_options.object_delay_samples = config_.object_delay_samples;
            render_options.tail_seconds = config_.tail_seconds;
            render_options.bank = config_.rosella_filterbank == JOC_ROSELLA_FILTERBANK_CAPTURED
                                      ? hrtf::RosellaBankKind::Captured
                                      : hrtf::RosellaBankKind::Public;
            if (status.ok()) {
                status = rosella_.open(model, render_options);
            }
            if (!status.ok()) {
                return Status::fail(status.code(), stage::kRender,
                                    "binaural setup failed: " + status.message());
            }
            rosella_ready_ = true;
            output_channels_ = 2;
        } else {
            hrtf::Field field;
            hrtf::Kernels kernels;
            Status status = Status::success();
            status = hrtf::load_jochrtf(config_.hrtf_path, &field);
            if (status.ok()) {
                status = config_.kernels_path.empty()
                             ? (kernels = hrtf::builtin_kernels(), Status::success())
                             : hrtf::load_kernels(config_.kernels_path, &kernels);
            }
            binaural::Profile profile = binaural::Profile::Mid;
            if (status.ok() && config_.binaural_mode == JOC_BINAURAL_NEAR) {
                profile = binaural::Profile::Near;
            } else if (status.ok() && config_.binaural_mode == JOC_BINAURAL_FAR) {
                profile = binaural::Profile::Far;
            }
            if (status.ok()) {
                binaural::RoomConstants room;
                room.enable_early_reflections = config_.jochrtf_room ? 1u : 0u;
                room.enable_late_room = room.enable_early_reflections;
                status = binaural_.open(field, kernels, profile, room);
            }
            if (!status.ok()) {
                return status;
            }
            binaural_ready_ = true;
            output_channels_ = 2;
        }
    } else {
        output_channels_ = JOC_OUTPUT_CHANNELS;
    }
    reset_state();
    return Status::success();
}

void Stream::apply_bed_positions(const audio::ProgramState& program) {
    if (bed_positions_ready_ || program.bed_labels.empty()) { return; }
    const auto bed = joc::scene_bed_layout(program);
    if (!bed.present) {
        return;
    }
    bed_positions_ready_ = true;
    if (!bed.bed_only) {
        return;
    }
    for (std::size_t slot = 0; slot < bed.channels.size() &&
                               slot < static_cast<std::size_t>(oamd::kObjects);
         ++slot) {
        const ::joc::joc::BedChannel channel = bed.channels[slot];
        double xyz[3] = {0.0, 0.0, 0.0};
        if (::joc::joc::bed_channel_adm_position(channel, xyz)) {
            if (binaural_ready_) {
                binaural_.set_fixed_position(static_cast<int>(slot) + 1, xyz);
            }
            if (rosella_ready_) {
                rosella_.set_fixed_position(static_cast<int>(slot) + 1, xyz);
            }
        }
        if (!speaker_enabled_) {
            continue;
        }
        std::uint16_t q15[3] = {0, 0, 0};
        if (!::joc::joc::layout_bed_anchor(speaker_.layout.out_ch_config, channel, q15) &&
            !::joc::joc::bed_channel_q15(channel, q15)) {
            continue;
        }
        speaker_.bed_override[slot] = true;
        for (int axis = 0; axis < oamd::kAxes; ++axis) {
            speaker_.bed_positions[slot][axis] = q15[axis];
        }
    }
}

Status Stream::push_eac3(const std::uint8_t* data, std::size_t size, std::size_t* consumed) {
    if (!rebuilder_) {
        return Status::fail(JOC_ERR_STATE, stage::kEmdf, "stream is not an E-AC-3 input");
    }
    if (!data && size) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kEmdf, "null metadata buffer");
    }
    if (consumed) { *consumed = size; }
    info_.bytes_in += size;
    const auto status = rebuilder_->push_metadata({data, size});
    return status.ok() ? process_ready_frames(false) : status;
}

Status Stream::push_bed(const float* interleaved, std::size_t samples, std::uint32_t channels,
                        std::size_t* consumed) {
    if (rebuilder_ == nullptr) {
        return Status::fail(JOC_ERR_STATE, stage::kDsp, "stream is not an E-AC-3 input");
    }
    if (channels != 6u && channels != 8u) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kDsp,
                            "the core PCM must be interleaved as 6 or 8 channels, got " +
                                std::to_string(channels));
    }
    if (bed_input_channels_ == 0u) {
        bed_input_channels_ = channels;
    } else if (bed_input_channels_ != channels) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kDsp,
                            "the core PCM channel count changed from " +
                                std::to_string(bed_input_channels_) + " to " +
                                std::to_string(channels));
    }
    if (consumed != nullptr) {
        *consumed = samples;
    }
    if (interleaved != nullptr && samples != 0u) {
        bed_pending_.insert(bed_pending_.end(), interleaved,
                            interleaved + samples * static_cast<std::size_t>(channels));
    }
    return process_ready_frames(false);
}

Status Stream::push_objects16(const float* planar16, std::size_t samples, std::size_t* consumed) {
    if (consumed != nullptr) {
        *consumed = samples;
    }
    if (planar16 == nullptr || samples == 0u) {
        return Status::success();
    }
    // Queued as whole frames, each planar [16][kFrameSamples]: the shape the
    // objects16 output writes, so a host can feed a batch back unchanged.
    constexpr std::size_t kFrameValues =
        static_cast<std::size_t>(JOC_OUTPUT_CHANNELS) * kFrameSamples;
    for (std::size_t offset = 0; offset < samples; offset += kFrameSamples) {
        const std::size_t count = std::min(kFrameSamples, samples - offset);
        const std::size_t base = objects_pending_.size();
        const float* frame = planar16 + (offset / kFrameSamples) * kFrameValues;
        objects_pending_.resize(base + kFrameValues, 0.0f);
        for (std::size_t channel = 0; channel < JOC_OUTPUT_CHANNELS; ++channel) {
            std::memcpy(objects_pending_.data() + base + channel * kFrameSamples,
                        frame + channel * kFrameSamples, count * sizeof(float));
        }
    }
    return process_objects16_frames(false);
}

Status Stream::push_pcm_layout(const float* interleaved, std::size_t samples,
                               std::uint32_t channels, std::size_t* consumed) {
    if (consumed != nullptr) {
        *consumed = 0;
    }
    if (config_.input != JOC_STREAM_IN_PCM_LAYOUT || info_.ended) {
        return Status::fail(JOC_ERR_STATE, stage::kRender, "stream is not accepting PCM layout input");
    }
    if (samples == 0u) { return process_pcm_layout_frames(false); }
    if (!interleaved) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kRender, "null PCM layout input");
    }
    if (!channels) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kMultichannelPcm,
                            "PCM channel count is required");
    }
    if (!pcm_input_.layout()) {
        multichannel::Options options;
        options.layout = config_.pcm_layout;
        options.channels = channels;
        options.gain_db = config_.gain_db;
        const auto configured = pcm_input_.open(options);
        if (!configured.ok()) { return configured; }
    } else if (pcm_input_.layout()->channels.size() != channels) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kMultichannelPcm,
                            "PCM channel count changed mid-stream");
    }
    const auto status = pcm_input_.push({interleaved, samples * channels});
    if (!status.ok()) {
        return status;
    }
    if (consumed != nullptr) {
        *consumed = samples;
    }
    return process_pcm_layout_frames(false);
}

Status Stream::process_pcm_layout_frames(bool drain_all) {
    if (drain_all && pcm_input_.layout()) {
        const auto finished = pcm_input_.finish();
        if (!finished.ok()) { return finished; }
    }
    while (pcm_input_.ready()) {
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) { break; }
        const auto frame = pcm_input_.pull(object_frame_);
        if (!frame.ok()) { return frame; }
        const auto rendered = render_object_frame();
        if (!rendered.ok()) { return rendered; }
        ++info_.frames_in;
        info_.samples_in += object_frame_.frame_samples;
    }
    return Status::success();
}

Status Stream::process_objects16_frames(bool drain_all) {
    constexpr std::size_t kFrameValues =
        static_cast<std::size_t>(JOC_OUTPUT_CHANNELS) * kFrameSamples;
    while (objects_pending_.size() - objects_read_offset_ >= kFrameValues) {
        // Leave the rest queued, in order, for a later push or for flush().
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) {
            break;
        }
        const auto first = objects_pending_.begin() +
                           static_cast<std::ptrdiff_t>(objects_read_offset_);
        objects_frame_.assign(first, first + static_cast<std::ptrdiff_t>(kFrameValues));
        objects_read_offset_ += kFrameValues;
        const Status rendered = render_objects16(objects_frame_);
        if (!rendered.ok()) {
            return rendered;
        }
        ++info_.frames_in;
        info_.samples_in += kFrameSamples;
    }
    if (objects_read_offset_ == objects_pending_.size()) {
        objects_pending_.clear();
        objects_read_offset_ = 0;
    } else if (objects_read_offset_ >= (1u << 20)) {
        // Erasing from the front moves the remainder, so it is only worth doing
        // once the consumed prefix is large enough to pay for the move.
        objects_pending_.erase(
            objects_pending_.begin(),
            objects_pending_.begin() + static_cast<std::ptrdiff_t>(objects_read_offset_));
        objects_read_offset_ = 0;
    }
    return Status::success();
}

Status Stream::process_ready_frames(bool drain_all) {
    if (!rebuilder_) { return Status::success(); }
    const auto& stats = rebuilder_->stats();
    info_.oamd_payloads = stats.oamd_payloads;
    info_.missing_joc_frames = stats.missing_joc_frames;
    info_.truncated_joc_frames = stats.truncated_joc_frames;
    info_.objects_clamped_frames = stats.objects_clamped_frames;
    info_.extra_container_frames = stats.extra_container_frames;
    info_.chanmap_pair_mismatch_frames = stats.chanmap_pair_mismatch_frames;
    info_.bed_mask_mismatch_frames = stats.bed_mask_mismatch_frames;

    const auto channels = audio::channels(rebuilder_->layout());
    if (channels && bed_input_channels_ && channels != bed_input_channels_) {
        return Status::fail(JOC_ERR_JOC_UNSUPPORTED_VARIANT, "eac3",
                            "core_channel_count_mismatch: expected " + std::to_string(channels) +
                            " channels, got " + std::to_string(bed_input_channels_));
    }
    const auto values = kFrameSamples * channels;
    while (rebuilder_->ready() && bed_pending_.size() - bed_read_offset_ >= values) {
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) { break; }
        core_pcm_.layout = rebuilder_->layout();
        core_pcm_.pts_samples = info_.samples_in;
        const float* first = bed_pending_.data() + bed_read_offset_;
        core_pcm_.interleaved.assign(first, first + values);
        const auto status = rebuilder_->rebuild(core_pcm_, object_frame_);
        if (!status.ok()) { return status; }
        bed_read_offset_ += values;
        compact_bed_pending();

        const auto rendered = render_object_frame();
        if (!rendered.ok()) { return rendered; }
        ++info_.frames_in;
        info_.samples_in += kFrameSamples;
    }
    return Status::success();
}

void Stream::compact_bed_pending() {
    if (bed_read_offset_ == 0) {
        return;
    }
    if (bed_read_offset_ == bed_pending_.size()) {
        bed_pending_.clear();
        bed_read_offset_ = 0;
    } else if (bed_read_offset_ >= (1u << 20)) {
        // Erasing from the front moves the remainder, so it is only worth doing
        // once the consumed prefix is large enough to pay for the move.
        bed_pending_.erase(bed_pending_.begin(),
                           bed_pending_.begin() + static_cast<std::ptrdiff_t>(bed_read_offset_));
        bed_read_offset_ = 0;
    }
}

Status Stream::render_object_frame() {
    auto& frame = object_frame_;
    if (!frame.valid() || frame.object_count >= JOC_OUTPUT_CHANNELS ||
        frame.frame_samples > kFrameSamples) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kRender,
                            "object frame exceeds the fixed renderer input or is invalid");
    }
    pending_metadata_.reset();
    if (frame.metadata) {
        apply_bed_positions(frame.metadata->program);
        pending_metadata_ = oamd::make_update(std::move(*frame.metadata));
    }
    // Keep the legacy [16][1536] padding at the renderer boundary.
    if (frame.object_count + 1 == JOC_OUTPUT_CHANNELS && frame.frame_samples == kFrameSamples) {
        return render_objects16(frame.pcm_planar);
    }
    objects_frame_.assign(JOC_OUTPUT_CHANNELS * kFrameSamples, 0.0f);
    for (std::size_t i = 0; i <= frame.object_count; ++i) {
        std::copy_n(frame.plane(i), frame.frame_samples, objects_frame_.data() + i * kFrameSamples);
    }
    return render_objects16(objects_frame_);
}

Status Stream::render_objects16(const std::vector<float>& objects16) {
    if (config_.output == JOC_STREAM_OUT_PCM_OBJECTS16) {
        output_.insert(output_.end(), objects16.begin(), objects16.end());
        info_.frames_out++;
        info_.samples_out += kFrameSamples;
        return Status::success();
    }
    if (speaker_enabled_) {
        std::string error;
        const Status stepped =
            speaker::step(&speaker_, objects16,
                          pending_metadata_ ? &*pending_metadata_ : nullptr,
                          &error);
        if (!stepped.ok()) {
            return Status::fail(stepped.code(), stage::kRender, error);
        }
        output_.reserve(output_.size() + speaker_.output.size());
        for (const double value : speaker_.output) {
            output_.push_back(static_cast<float>(value));
        }
        info_.frames_out++;
        info_.samples_out += kFrameSamples;
        return Status::success();
    }
    if (rosella_ready_) {
        return render_rosella_objects16(objects16);
    }

    const Status submitted =
        binaural_.submit_frame(objects16.data(),
                               pending_metadata_ ? &*pending_metadata_ : nullptr,
                               static_cast<std::int64_t>(info_.frames_out),
                               object_frame_.outer_offset,
                               static_cast<std::int64_t>(config_.object_delay_samples));
    if (!submitted.ok()) {
        return submitted;
    }
    binaural_.take_output(&produced_);
    output_.reserve(output_.size() + produced_.size());
    for (const double value : produced_) {
        output_.push_back(static_cast<float>(value));
    }
    info_.frames_out++;
    info_.samples_out += produced_.size() / 2u;
    return Status::success();
}

// The Rosella runtime is driven exactly like the SOFA runtime (the same frame,
// update, frame index, outer offset and object delay), but it renders in chunks
// of its own size (64 frames by default), so a frame usually yields either
// nothing or a whole chunk.  Its output therefore waits in a FIFO and is released
// one frame's worth at a time, which keeps the stream's contract intact: pushing
// one syncframe leaves exactly JOC_FRAME_SAMPLES samples for the caller to pull,
// and nothing is dropped or counted twice.  pull() and flush() release the rest.
Status Stream::render_rosella_objects16(const std::vector<float>& objects16) {
    const Status submitted =
        rosella_.submit_frame(objects16.data(),
                              pending_metadata_ ? &*pending_metadata_ : nullptr,
                              static_cast<std::int64_t>(info_.frames_out),
                              object_frame_.outer_offset,
                              static_cast<std::int64_t>(config_.object_delay_samples));
    if (!submitted.ok()) {
        return submitted;
    }
    rosella_.take_output(&produced_);
    if (!produced_.empty()) {
        rosella_pending_.insert(rosella_pending_.end(), produced_.begin(), produced_.end());
    }
    release_rosella_output(kFrameSamples);
    info_.frames_out++;
    // Counted as the runtime produces it, which is also how the SOFA path counts:
    // the totals are identical, only the frame they appear on differs.
    info_.samples_out += produced_.size() / 2u;
    return Status::success();
}

void Stream::release_rosella_output(std::size_t limit) {
    if (!rosella_ready_ || limit == 0u) {
        return;
    }
    const std::size_t count = std::min(limit, rosella_pending_samples());
    if (count == 0u) {
        return;
    }
    const std::size_t values = count * 2u;
    output_.reserve(output_.size() + values);
    for (std::size_t index = 0; index < values; ++index) {
        output_.push_back(static_cast<float>(rosella_pending_[rosella_read_offset_ + index]));
    }
    rosella_read_offset_ += values;
    if (rosella_read_offset_ == rosella_pending_.size()) {
        rosella_pending_.clear();
        rosella_read_offset_ = 0;
    }
}

Status Stream::pull(float* destination, std::size_t capacity_samples, std::size_t* produced) {
    if (produced != nullptr) {
        *produced = 0;
    }
    if (destination == nullptr || produced == nullptr) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kOutput, "null pull buffer");
    }
    // Rendered Rosella samples that the frame-at-a-time release above has not
    // handed over yet are still the caller's to take; releasing them here keeps
    // buffered_samples() and the amount pull() can deliver the same number.
    release_rosella_output(capacity_samples);
    const std::size_t available = buffered_samples();
    const std::size_t count = std::min(capacity_samples, available);
    if (count != 0u) {
        std::memcpy(destination, output_.data() + read_offset_,
                    count * output_channels_ * sizeof(float));
        read_offset_ += count * output_channels_;
        if (read_offset_ == output_.size()) {
            output_.clear();
            read_offset_ = 0;
        } else if (read_offset_ > (1u << 20)) {
            output_.erase(output_.begin(),
                          output_.begin() + static_cast<std::ptrdiff_t>(read_offset_));
            read_offset_ = 0;
        }
    }
    *produced = static_cast<std::uint32_t>(count);
    return Status::success();
}

Status Stream::flush() {
    // Input has ended, so drain what the cap held back: nothing else will
    // trigger rendering.
    const Status pending = rebuilder_ ? rebuilder_->finish_metadata() : Status::success();
    if (!pending.ok()) {
        return pending;
    }
    const Status remaining = process_ready_frames(true);
    if (!remaining.ok()) {
        return remaining;
    }
    if (rebuilder_ && (rebuilder_->ready() || bed_pending_.size() != bed_read_offset_)) {
        return Status::fail(JOC_ERR_INPUT_FORMAT, stage::kDsp,
                            "E-AC-3 metadata and core PCM end at different samples");
    }
    const Status pcm = process_pcm_layout_frames(true);
    if (!pcm.ok()) { return pcm; }
    const Status objects = process_objects16_frames(true);
    if (!objects.ok()) {
        return objects;
    }
    if (binaural_ready_) {
        std::vector<double> tail;
        const Status drained =
            binaural_.finish(binaural_.finish_capacity(config_.tail_seconds), &tail);
        if (!drained.ok()) {
            return drained;
        }
        output_.reserve(output_.size() + tail.size());
        for (const double value : tail) {
            output_.push_back(static_cast<float>(value));
        }
        info_.samples_out += tail.size() / 2u;
    }
    if (rosella_ready_) {
        std::vector<double> tail;
        const Status drained =
            rosella_.finish(rosella_.finish_capacity(config_.tail_seconds), &tail);
        if (!drained.ok()) {
            return drained;
        }
        // Everything the runtime produced as the program is released first: the
        // tail only sounds after it.  The program samples were already counted by
        // render_rosella_objects16, so only the tail is added here.
        release_rosella_output(rosella_pending_samples());
        output_.reserve(output_.size() + tail.size());
        for (const double value : tail) {
            output_.push_back(static_cast<float>(value));
        }
        info_.samples_out += tail.size() / 2u;
    }
    info_.ended = 1;
    return Status::success();
}

Status Stream::reset() {
    if (rebuilder_ == nullptr && !speaker_enabled_ && !binaural_ready_ && !rosella_ready_ &&
        config_.input != JOC_STREAM_IN_PCM_OBJECTS16 && config_.input != JOC_STREAM_IN_PCM_LAYOUT) {
        return Status::fail(JOC_ERR_STATE, stage::kRender, "stream is not created");
    }
    reset_state();
    if (rebuilder_) {
        return rebuilder_->open({config_.gain_db, config_.native_threads,
                                 config_.object_delay_samples});
    }
    return Status::success();
}

}  // namespace joc::stream
