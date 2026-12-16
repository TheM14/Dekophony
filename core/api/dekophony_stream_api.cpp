#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "foundation/status.h"
#include "dekophony/object_audio_abi.h"
#include "dekophony_core.h"
#include "dekophony_stream.h"
#include "stream/stream.h"

struct dekophony_stream {
    dekophony::stream::Stream instance;
    std::unique_ptr<dekophony::audio::abi::FrameReader> reader;
};

namespace {

dekophony_error finish_stream(const dekophony::Status& status) {
    // The structured detail is not dropped here: dekophony_last_error_detail() reports
    // it for the streaming entry points as well as for the task API.
    dekophony::record_error_detail(status);
    return status.code();
}

dekophony::stream::Config to_config(const dekophony_stream_config& config) {
    dekophony::stream::Config out;
    out.input = config.input;
    out.output = config.output;
    if (config.input == DEKOPHONY_STREAM_IN_PCM_LAYOUT || config.input == DEKOPHONY_STREAM_IN_OBJECT_FRAME) {
        // PCM layout starts at zero. A complete object frame carries its own delay.
        out.metadata_offset = 0;
        out.object_delay_samples = 0;
    }
    if (config.speaker_layout_name != nullptr) { out.layout = config.speaker_layout_name; }
    if (config.speaker_metadata_offset != 0u) {
        out.metadata_offset = config.speaker_metadata_offset;
    }
    out.binaural_mode = config.binaural_mode != 0u ? config.binaural_mode : DEKOPHONY_BINAURAL_MID;
    if (config.binaural_tail_seconds > 0.0 ||
        (config.reserved_binaural_flags & DEKOPHONY_STREAM_F_EXPLICIT_TAIL) != 0u) {
        out.tail_seconds = config.binaural_tail_seconds;
    }
    if (config.object_delay_samples != 0u) {
        out.object_delay_samples = config.object_delay_samples;
    }
    out.gain_db = config.gain_db;
    out.native_threads = config.native_threads;
    if (config.personalized_headphone_path != nullptr) {
        out.personalized_headphone_path = config.personalized_headphone_path;
    }
    // 0 is "unset" here as well: the Rosella path defaults to the public bank.
    if (config.rosella_filterbank != 0u) {
        out.rosella_filterbank = config.rosella_filterbank;
    }
    if (config.pcm_layout != nullptr) { out.pcm_layout = config.pcm_layout; }
    return out;
}

dekophony_error create_stream(const dekophony_stream_config* config, dekophony_stream** out,
                              dekophony_object_frame_callback callback, void* context) try {
    if (config == nullptr || out == nullptr || config->struct_size != sizeof(dekophony_stream_config)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    auto stream = std::make_unique<dekophony_stream>();
    auto options = to_config(*config);
    if (callback) {
        if (config->output != DEKOPHONY_STREAM_OUT_OBJECT_FRAME) { return DEKOPHONY_ERR_INVALID_CONFIG; }
        auto writer = std::make_shared<dekophony::audio::abi::FrameWriter>();
        options.object_sink = [writer, callback, context](const dekophony::audio::ObjectAudioFrameView& view) {
            dekophony_object_frame frame{};
            const auto code = writer->write(view, frame);
            if (code != DEKOPHONY_OK) {
                return dekophony::Status::fail(code, dekophony::stage::kOutput, "cannot expose object frame");
            }
            const auto accepted = callback(context, &frame);
            if (accepted == DEKOPHONY_OK) { return dekophony::Status::success(); }
            const auto error = accepted > 0 && accepted <= DEKOPHONY_ERR_INTERNAL
                                   ? static_cast<dekophony_error>(accepted) : DEKOPHONY_ERR_INTERNAL;
            return dekophony::Status::fail(error, dekophony::stage::kOutput, "object frame callback failed");
        };
    }
    const auto status = stream->instance.create(options);
    if (!status.ok()) { return finish_stream(status); }
    if (config->input == DEKOPHONY_STREAM_IN_OBJECT_FRAME) {
        stream->reader = std::make_unique<dekophony::audio::abi::FrameReader>();
    }
    *out = stream.release();
    return DEKOPHONY_OK;
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

}  // namespace

extern "C" {

dekophony_error DEKOPHONY_CALL dekophony_stream_create(const dekophony_stream_config* config,
                                                      dekophony_stream** out) {
    return create_stream(config, out, nullptr, nullptr);
}

dekophony_error DEKOPHONY_CALL dekophony_stream_create_object_source(
    const dekophony_stream_config* config, dekophony_object_frame_callback callback,
    void* context, dekophony_stream** out) {
    if (!callback) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
    return create_stream(config, out, callback, context);
}

dekophony_error DEKOPHONY_CALL dekophony_stream_push_object_frame(
    dekophony_stream* stream, const dekophony_object_frame* frame) try {
    if (!stream || !frame) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
    if (!stream->reader) { return DEKOPHONY_ERR_STATE; }
    dekophony::audio::ObjectAudioFrameView view;
    const auto code = stream->reader->read(frame, view);
    if (code != DEKOPHONY_OK) {
        return finish_stream(dekophony::Status::fail(code, dekophony::stage::kRender,
                                                     "invalid or unsupported object frame"));
    }
    return finish_stream(stream->instance.push_object_frame(view));
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_stream_push(dekophony_stream* stream, const dekophony_stream_buffer* input,
                                   std::uint32_t* consumed_samples, std::uint32_t* consumed_bytes) try {
    if (stream == nullptr || input == nullptr ||
        input->struct_size != sizeof(dekophony_stream_buffer)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    const dekophony::Status status = [&] {
        if (input->kind == DEKOPHONY_STREAM_IN_EAC3) {
            std::size_t consumed = 0;
            const dekophony::Status pushed =
                stream->instance.push_eac3(input->bytes, input->byte_count, &consumed);
            if (consumed_bytes != nullptr) {
                *consumed_bytes = static_cast<std::uint32_t>(consumed);
            }
            return pushed;
        }
        if (input->kind == DEKOPHONY_STREAM_IN_PCM_OBJECTS16) {
            std::size_t consumed = 0;
            const dekophony::Status pushed =
                stream->instance.push_objects16(input->pcm, input->sample_count, &consumed);
            if (consumed_samples != nullptr) {
                *consumed_samples = static_cast<std::uint32_t>(consumed);
            }
            return pushed;
        }
        if (input->kind == DEKOPHONY_STREAM_IN_PCM_LAYOUT) {
            if (input->sample_rate != 0u && input->sample_rate != 48000u) {
                return dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, dekophony::stage::kRender,
                                         "PCM layout input must be 48 kHz");
            }
            std::size_t consumed = 0;
            const dekophony::Status pushed = stream->instance.push_pcm_layout(
                input->pcm, input->sample_count, input->channels, &consumed);
            if (consumed_samples != nullptr) {
                *consumed_samples = static_cast<std::uint32_t>(consumed);
            }
            return pushed;
        }
        if (input->kind != DEKOPHONY_STREAM_IN_CORE_PCM ||
            (input->sample_rate && input->sample_rate != dekophony::audio::kSampleRate) ||
            (!input->pcm && input->sample_count)) {
            return dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, dekophony::stage::kDsp,
                                     "expected 48 kHz interleaved core PCM");
        }
        std::size_t consumed = 0;
        const std::uint32_t channels = input->channels != 0u ? input->channels : 6u;
        const dekophony::Status pushed =
            stream->instance.push_core_pcm(input->pcm, input->sample_count, channels, &consumed);
        if (consumed_samples != nullptr) {
            *consumed_samples = static_cast<std::uint32_t>(consumed);
        }
        return pushed;
    }();
    return finish_stream(status);
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_stream_pull(dekophony_stream* stream, dekophony_stream_buffer* output,
                                   std::uint32_t* produced_samples) try {
    if (stream == nullptr || output == nullptr || output->out_pcm == nullptr ||
        output->struct_size != sizeof(dekophony_stream_buffer)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    std::size_t produced = 0;
    const dekophony::Status status =
        stream->instance.pull(output->out_pcm, output->sample_count, &produced);
    if (!status.ok()) {
        return finish_stream(status);
    }
    if (produced_samples != nullptr) {
        *produced_samples = static_cast<std::uint32_t>(produced);
    }
    output->sample_count = static_cast<std::uint32_t>(produced);
    return DEKOPHONY_OK;
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_stream_flush(dekophony_stream* stream) try {
    if (stream == nullptr) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    return finish_stream(stream->instance.flush());
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_stream_reset(dekophony_stream* stream) try {
    if (stream == nullptr) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    return finish_stream(stream->instance.reset());
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_stream_status(const dekophony_stream* stream, dekophony_stream_status_info* out) {
    // The info struct only grows by appending fields, so a caller built against
    // the previous size still gets every field it knows about.
    constexpr uint32_t kSizeBeforeTruncatedFrames = static_cast<uint32_t>(
        offsetof(dekophony_stream_status_info, truncated_joc_frames));
    if (stream == nullptr || out == nullptr ||
        (out->struct_size != sizeof(dekophony_stream_status_info) &&
         out->struct_size != kSizeBeforeTruncatedFrames)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    const dekophony::stream::Info& info = stream->instance.info();
    out->frames_in = info.frames_in;
    out->frames_out = info.frames_out;
    out->samples_in = info.samples_in;
    out->samples_out = info.samples_out;
    out->bytes_in = info.bytes_in;
    out->buffered_samples = stream->instance.buffered_samples();
    out->oamd_payloads = info.oamd_payloads;
    out->oamd_transitions = info.oamd_transitions;
    out->missing_joc_frames = info.missing_joc_frames;
    out->objects_clamped_frames = info.objects_clamped_frames;
    out->extra_container_frames = info.extra_container_frames;
    out->chanmap_pair_mismatch_frames = info.chanmap_pair_mismatch_frames;
    out->bed_mask_mismatch_frames = info.bed_mask_mismatch_frames;
    out->output_channels = info.output_channels;
    out->ended = info.ended;
    if (out->struct_size > kSizeBeforeTruncatedFrames) {
        out->truncated_joc_frames = info.truncated_joc_frames;
    }
    return DEKOPHONY_OK;
}

dekophony_error DEKOPHONY_CALL dekophony_stream_destroy(dekophony_stream* stream) {
    delete stream;
    return DEKOPHONY_OK;
}

}  // extern "C"
