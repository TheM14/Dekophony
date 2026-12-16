#include "stream/stream.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "foundation/status.h"
#include "foundation/module_client.h"

namespace dekophony::stream {

namespace {

constexpr std::size_t kFrameSamples = DEKOPHONY_FRAME_SAMPLES;

void pad_object_planes(const audio::ObjectAudioFrameView& frame, std::size_t planes,
                       std::vector<float>& output) {
    output.assign(planes * kFrameSamples, 0.0f);
    for (std::size_t i = 0; i <= frame.object_count; ++i) {
        std::copy_n(frame.plane(i), frame.frame_samples, output.data() + i * kFrameSamples);
    }
}

}  // namespace

void Stream::reset_state() {
    sink_failed_ = false;
    object_frame_ = {};
    core_input_channels_ = 0;
    pending_core_pcm_.clear();
    core_read_offset_ = 0;
    pcm_input_.reset();
    pcm_channels_ = 0;
    pending_objects16_.clear();
    objects16_read_offset_ = 0;
    output_.clear();
    read_offset_ = 0;
    info_ = Info();
    info_.output_channels = output_channels_;
    binaural_pending_.clear();
    binaural_read_offset_ = 0;
}

Status Stream::create(const Config& config) {
    if (rebuilder_ != nullptr) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "stream already created");
    }
    config_ = config;
    if (config_.input > DEKOPHONY_STREAM_IN_OBJECT_FRAME ||
        config_.output > DEKOPHONY_STREAM_OUT_OBJECT_FRAME) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender, "unknown stream kind");
    }
    if (config_.output == DEKOPHONY_STREAM_OUT_OBJECT_FRAME &&
        (!config_.object_sink || (config_.input != DEKOPHONY_STREAM_IN_EAC3 &&
                                  config_.input != DEKOPHONY_STREAM_IN_PCM_LAYOUT))) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender,
                            "an object source needs E-AC-3 or layout PCM input and a frame callback");
    }
    if (config_.input == DEKOPHONY_STREAM_IN_OBJECT_FRAME &&
        config_.output == DEKOPHONY_STREAM_OUT_PCM_OBJECTS16) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender,
                            "object frame input requires a speaker or binaural output");
    }
    if (config_.input == DEKOPHONY_STREAM_IN_PCM_OBJECTS16 &&
        config_.output == DEKOPHONY_STREAM_OUT_PCM_OBJECTS16) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender,
                            "objects16 input with objects16 output would do nothing");
    }
    if (config_.input == DEKOPHONY_STREAM_IN_PCM_LAYOUT && !config_.pcm_layout.empty() &&
        config_.pcm_layout != "auto" && !dekophony_multichannel_pcm_channels(config_.pcm_layout.c_str())) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kMultichannelPcm,
                            "unknown PCM layout: " + config_.pcm_layout);
    }

    if (config_.input == DEKOPHONY_STREAM_IN_EAC3) {
        rebuilder_ = std::make_unique<joc_backend::Rebuilder>();
        const auto status = rebuilder_->open({config_.gain_db, config_.native_threads,
                                               config_.object_delay_samples});
        if (!status.ok()) { return status; }
    }

    if (config_.output == DEKOPHONY_STREAM_OUT_SPEAKER) {
        speaker::Options options;
        options.layout = config_.layout;
        if (config_.input != DEKOPHONY_STREAM_IN_OBJECT_FRAME || config_.metadata_offset) {
            options.metadata_offset = config_.metadata_offset;
        }
        const auto status = speaker_backend::create(options, speaker_);
        if (!status.ok()) { return status; }
        output_channels_ = speaker_->output_channels();
    } else if (config_.output == DEKOPHONY_STREAM_OUT_BINAURAL) {
        if (config_.personalized_headphone_path.empty()) {
            return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender,
                                "binaural rendering requires a Rosella .personalized_headphone model");
        }
        if (config_.rosella_filterbank > DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED) {
            return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kRender, "invalid Rosella filterbank");
        }
        auto renderer = std::make_unique<binaural_backend::Renderer>();
        const auto status = renderer->open(config_.personalized_headphone_path, config_.binaural_mode,
                                           config_.rosella_filterbank, config_.tail_seconds);
        if (!status.ok()) {
            return Status::fail(status.code(), stage::kRender,
                                "binaural setup failed: " + status.message());
        }
        headphones_ = std::move(renderer);
        output_channels_ = 2;
    } else if (config_.output == DEKOPHONY_STREAM_OUT_OBJECT_FRAME) {
        output_channels_ = 0;
    } else {
        output_channels_ = DEKOPHONY_OUTPUT_CHANNELS;
    }
    reset_state();
    return Status::success();
}

Status Stream::push_eac3(const std::uint8_t* data, std::size_t size, std::size_t* consumed) {
    if (!rebuilder_ || sink_failed_ || (config_.object_sink && info_.ended)) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kEmdf, "stream is not accepting E-AC-3 metadata");
    }
    if (!data && size) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kEmdf, "null metadata buffer");
    }
    if (consumed) { *consumed = size; }
    info_.bytes_in += size;
    const auto status = rebuilder_->push_metadata({data, size});
    return status.ok() ? process_ready_frames(false) : status;
}

Status Stream::push_core_pcm(const float* interleaved, std::size_t samples, std::uint32_t channels,
                             std::size_t* consumed) {
    if (!rebuilder_ || sink_failed_ || (config_.object_sink && info_.ended)) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kDsp, "stream is not accepting core PCM");
    }
    if (channels != 6u && channels != 8u) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kDsp,
                            "the core PCM must be interleaved as 6 or 8 channels, got " +
                                std::to_string(channels));
    }
    if (core_input_channels_ == 0u) {
        core_input_channels_ = channels;
    } else if (core_input_channels_ != channels) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kDsp,
                            "the core PCM channel count changed from " +
                                std::to_string(core_input_channels_) + " to " +
                                std::to_string(channels));
    }
    if (consumed != nullptr) {
        *consumed = samples;
    }
    if (interleaved != nullptr && samples != 0u) {
        pending_core_pcm_.insert(pending_core_pcm_.end(), interleaved,
                                 interleaved + samples * static_cast<std::size_t>(channels));
    }
    return process_ready_frames(false);
}

Status Stream::push_object_frame(const audio::ObjectAudioFrameView& frame) {
    if (config_.input != DEKOPHONY_STREAM_IN_OBJECT_FRAME || info_.ended) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "stream is not accepting object frames");
    }
    if (frame.pts_samples != info_.samples_in) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender, "discontinuous object frame PTS");
    }
    const auto status = render_object_frame(frame);
    if (status.ok()) {
        ++info_.frames_in;
        info_.samples_in += frame.frame_samples;
    }
    return status;
}

Status Stream::push_objects16(const float* planar16, std::size_t samples, std::size_t* consumed) {
    if (config_.input != DEKOPHONY_STREAM_IN_PCM_OBJECTS16 || info_.ended) {
        if (consumed) { *consumed = 0; }
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "stream is not accepting objects16 input");
    }
    if (consumed) { *consumed = samples; }
    if (planar16 == nullptr || samples == 0u) {
        return Status::success();
    }
    // Queued as whole frames, each planar [16][kFrameSamples]: the shape the
    // objects16 output writes, so a host can feed a batch back unchanged.
    constexpr std::size_t kFrameValues =
        static_cast<std::size_t>(DEKOPHONY_OUTPUT_CHANNELS) * kFrameSamples;
    for (std::size_t offset = 0; offset < samples; offset += kFrameSamples) {
        const std::size_t count = std::min(kFrameSamples, samples - offset);
        const std::size_t base = pending_objects16_.size();
        const float* frame = planar16 + (offset / kFrameSamples) * kFrameValues;
        pending_objects16_.resize(base + kFrameValues, 0.0f);
        for (std::size_t channel = 0; channel < DEKOPHONY_OUTPUT_CHANNELS; ++channel) {
            std::memcpy(pending_objects16_.data() + base + channel * kFrameSamples,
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
    if (config_.input != DEKOPHONY_STREAM_IN_PCM_LAYOUT || sink_failed_ || info_.ended) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "stream is not accepting PCM layout input");
    }
    if (samples == 0u) { return process_pcm_layout_frames(false); }
    if (!interleaved) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender, "null PCM layout input");
    }
    if (!channels) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kMultichannelPcm,
                            "PCM channel count is required");
    }
    if (!pcm_input_) {
        if (dekophony_multichannel_pcm_abi_version() != DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION) {
            return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, stage::kMultichannelPcm, "PCM ABI version mismatch");
        }
        dekophony_pcm_source* source = nullptr;
        auto configured = module_status(dekophony_multichannel_pcm_create(
            config_.pcm_layout.c_str(), channels, config_.gain_db, nullptr, 0, &source),
            dekophony_multichannel_pcm_last_error);
        if (!configured.ok()) { return configured; }
        pcm_input_.reset(source);
        pcm_channels_ = channels;
    } else if (pcm_channels_ != channels) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kMultichannelPcm,
                            "PCM channel count changed mid-stream");
    }
    const auto status = module_status(dekophony_multichannel_pcm_push(pcm_input_.get(), interleaved, samples),
                                      dekophony_multichannel_pcm_last_error);
    if (!status.ok()) {
        return status;
    }
    if (consumed != nullptr) {
        *consumed = samples;
    }
    return process_pcm_layout_frames(false);
}

Status Stream::process_pcm_layout_frames(bool drain_all) {
    if (!pcm_input_) { return Status::success(); }
    if (drain_all) {
        const auto finished = module_status(dekophony_multichannel_pcm_finish(pcm_input_.get()),
                                            dekophony_multichannel_pcm_last_error);
        if (!finished.ok()) { return finished; }
    }
    while (dekophony_multichannel_pcm_ready(pcm_input_.get())) {
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) { break; }
        dekophony_object_frame input{};
        const auto status = module_status(dekophony_multichannel_pcm_pull(pcm_input_.get(), &input),
                                          dekophony_multichannel_pcm_last_error);
        if (!status.ok()) { return status; }
        audio::ObjectAudioFrameView frame;
        const auto code = frame_reader_.read(&input, frame);
        if (code != DEKOPHONY_OK) { return Status::fail(code, stage::kMultichannelPcm, "invalid PCM frame"); }
        const auto input_samples = frame.frame_samples;
        // Padding belongs to legacy stream output. Never modify the borrowed source.
        if ((speaker_ || headphones_) && input_samples < kFrameSamples) {
            pad_object_planes(frame, frame.object_count + 1u, padded_planes_);
            frame.pcm_planar = padded_planes_;
            frame.frame_samples = DEKOPHONY_FRAME_SAMPLES;
        }
        const auto rendered = render_object_frame(frame);
        if (!rendered.ok()) { return rendered; }
        ++info_.frames_in;
        info_.samples_in += input_samples;
    }
    return Status::success();
}

Status Stream::process_objects16_frames(bool drain_all) {
    constexpr std::size_t kFrameValues =
        static_cast<std::size_t>(DEKOPHONY_OUTPUT_CHANNELS) * kFrameSamples;
    while (pending_objects16_.size() - objects16_read_offset_ >= kFrameValues) {
        // Leave the rest queued, in order, for a later push or for flush().
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) {
            break;
        }
        const auto first = pending_objects16_.begin() +
                           static_cast<std::ptrdiff_t>(objects16_read_offset_);
        object_frame_.pts_samples = info_.samples_in;
        object_frame_.frame_samples = DEKOPHONY_FRAME_SAMPLES;
        object_frame_.object_count = DEKOPHONY_OUTPUT_CHANNELS - 1;
        object_frame_.metadata.reset();
        object_frame_.pcm_planar.assign(first, first + static_cast<std::ptrdiff_t>(kFrameValues));
        objects16_read_offset_ += kFrameValues;
        const Status rendered = render_object_frame(object_frame_.view());
        if (!rendered.ok()) {
            return rendered;
        }
        ++info_.frames_in;
        info_.samples_in += kFrameSamples;
    }
    if (objects16_read_offset_ == pending_objects16_.size()) {
        pending_objects16_.clear();
        objects16_read_offset_ = 0;
    } else if (objects16_read_offset_ >= (1u << 20)) {
        // Erasing from the front moves the remainder, so it is only worth doing
        // once the consumed prefix is large enough to pay for the move.
        pending_objects16_.erase(
            pending_objects16_.begin(),
            pending_objects16_.begin() + static_cast<std::ptrdiff_t>(objects16_read_offset_));
        objects16_read_offset_ = 0;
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
    if (channels && core_input_channels_ && channels != core_input_channels_) {
        return Status::fail(DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT, "eac3",
                            "core_channel_count_mismatch: expected " + std::to_string(channels) +
                            " channels, got " + std::to_string(core_input_channels_));
    }
    const auto values = kFrameSamples * channels;
    while (rebuilder_->ready() && pending_core_pcm_.size() - core_read_offset_ >= values) {
        if (!drain_all && buffered_samples() >= kMaxRenderAheadSamples) { break; }
        const float* first = pending_core_pcm_.data() + core_read_offset_;
        const audio::CorePcmView pcm{rebuilder_->layout(), audio::kSampleRate, info_.samples_in, {first, values}};
        const auto status = rebuilder_->rebuild_view(pcm, joc_frame_);
        if (!status.ok()) { return status; }
        core_read_offset_ += values;
        compact_core_pcm();

        audio::ObjectAudioFrameView frame;
        const auto code = frame_reader_.read(joc_frame_.frame(), frame);
        if (code != DEKOPHONY_OK) { return Status::fail(code, "joc", "invalid object frame"); }
        const auto rendered = render_object_frame(frame);
        if (!rendered.ok()) { return rendered; }
        ++info_.frames_in;
        info_.samples_in += kFrameSamples;
    }
    return Status::success();
}

void Stream::compact_core_pcm() {
    if (core_read_offset_ == 0) {
        return;
    }
    if (core_read_offset_ == pending_core_pcm_.size()) {
        pending_core_pcm_.clear();
        core_read_offset_ = 0;
    } else if (core_read_offset_ >= (1u << 20)) {
        // Erasing from the front moves the remainder, so it is only worth doing
        // once the consumed prefix is large enough to pay for the move.
        pending_core_pcm_.erase(
            pending_core_pcm_.begin(),
            pending_core_pcm_.begin() + static_cast<std::ptrdiff_t>(core_read_offset_));
        core_read_offset_ = 0;
    }
}

Status Stream::render_object_frame(audio::ObjectAudioFrameView frame) {
    if (speaker_) {
        const auto rendered = speaker_->render_view(frame, rendered_pcm_);
        if (!rendered.ok()) { return rendered; }
        output_.reserve(output_.size() + rendered_pcm_.size());
        for (const double sample : rendered_pcm_) { output_.push_back(static_cast<float>(sample)); }
        ++info_.frames_out;
        info_.samples_out += frame.frame_samples;
        return Status::success();
    }
    if (headphones_) {
        if (config_.input != DEKOPHONY_STREAM_IN_OBJECT_FRAME || config_.object_delay_samples) {
            frame.object_delay_samples = config_.object_delay_samples;
        }
        const auto status = headphones_->render(frame, stereo_);
        if (!status.ok()) { return status; }
        const auto pcm = stereo_.samples();
        if (!pcm.empty()) {
            binaural_pending_.insert(binaural_pending_.end(), pcm.begin(), pcm.end());
        }
        release_binaural_output(frame.frame_samples);
        ++info_.frames_out;
        info_.samples_out += pcm.size() / 2u;
        return Status::success();
    }
    if (config_.object_sink) {
        // The input was consumed before delivery. A failed callback cannot be
        // retried without resetting the source and the consumer together.
        sink_failed_ = true;
        const auto status = config_.object_sink(frame);
        if (!status.ok()) { return status; }
        sink_failed_ = false;
        ++info_.frames_out;
        info_.samples_out += frame.frame_samples;
        return Status::success();
    }
    if (!frame.valid() || frame.object_count >= DEKOPHONY_OUTPUT_CHANNELS ||
        frame.frame_samples > kFrameSamples) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender,
                            "object frame exceeds the fixed renderer input or is invalid");
    }
    // The raw C output retains its [16][1536] layout.
    if (frame.object_count + 1 == DEKOPHONY_OUTPUT_CHANNELS && frame.frame_samples == kFrameSamples) {
        output_.insert(output_.end(), frame.pcm_planar.begin(), frame.pcm_planar.end());
    } else {
        pad_object_planes(frame, DEKOPHONY_OUTPUT_CHANNELS, padded_planes_);
        output_.insert(output_.end(), padded_planes_.begin(), padded_planes_.end());
    }
    ++info_.frames_out;
    info_.samples_out += kFrameSamples;
    return Status::success();
}

// A renderer may return several frames at once. Release them in order across
// push, pull and flush without counting the same samples twice.
void Stream::release_binaural_output(std::size_t limit) {
    if (!headphones_ || limit == 0u) {
        return;
    }
    const std::size_t count = std::min(limit, binaural_pending_samples());
    if (count == 0u) {
        return;
    }
    const std::size_t values = count * 2u;
    output_.reserve(output_.size() + values);
    for (std::size_t index = 0; index < values; ++index) {
        output_.push_back(static_cast<float>(binaural_pending_[binaural_read_offset_ + index]));
    }
    binaural_read_offset_ += values;
    if (binaural_read_offset_ == binaural_pending_.size()) {
        binaural_pending_.clear();
        binaural_read_offset_ = 0;
    }
}

Status Stream::pull(float* destination, std::size_t capacity_samples, std::size_t* produced) {
    if (produced != nullptr) {
        *produced = 0;
    }
    if (config_.object_sink) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "object source delivers frames by callback");
    }
    if (destination == nullptr || produced == nullptr) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput, "null pull buffer");
    }
    // Rendered stereo samples that the frame-at-a-time release above has not
    // handed over yet are still the caller's to take; releasing them here keeps
    // buffered_samples() and the amount pull() can deliver the same number.
    release_binaural_output(capacity_samples);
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
    if (sink_failed_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "reset the failed object source");
    }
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
    if (rebuilder_ && (rebuilder_->ready() || pending_core_pcm_.size() != core_read_offset_)) {
        return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, stage::kDsp,
                            "E-AC-3 metadata and core PCM end at different samples");
    }
    const Status pcm = process_pcm_layout_frames(true);
    if (!pcm.ok()) { return pcm; }
    const Status objects = process_objects16_frames(true);
    if (!objects.ok()) {
        return objects;
    }
    if (headphones_) {
        const Status drained = headphones_->finish(stereo_);
        if (!drained.ok()) {
            return drained;
        }
        // Everything the runtime produced as the program is released first: the
        // tail only sounds after it.  The program samples were already counted by
        // render_object_frame, so only the tail is added here.
        release_binaural_output(binaural_pending_samples());
        const auto tail = stereo_.samples();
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
    if (rebuilder_ == nullptr && !speaker_ && !headphones_ &&
        config_.input != DEKOPHONY_STREAM_IN_PCM_OBJECTS16 && config_.input != DEKOPHONY_STREAM_IN_PCM_LAYOUT) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "stream is not created");
    }
    reset_state();
    if (headphones_) {
        const auto status = headphones_->reset();
        if (!status.ok()) { return status; }
    }
    if (speaker_) {
        const auto status = speaker_->reset();
        if (!status.ok()) { return status; }
    }
    if (rebuilder_) {
        return rebuilder_->open({config_.gain_db, config_.native_threads,
                                 config_.object_delay_samples});
    }
    return Status::success();
}

}  // namespace dekophony::stream
