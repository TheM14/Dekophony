#include "dekophony_joc.h"

#include <cstring>
#include <memory>
#include <vector>

#include "dekophony/bitstream_api.h"
#include "dekophony/joc_legacy.h"
#include "dekophony/metadata_inspection.h"
#include "dekophony/object_audio_abi.h"
#include "dekophony/rebuilder.h"
#include "emdf_parser.h"
#include "foundation/module_api.h"

namespace rebuild = dekophony::rebuild;
namespace audio = dekophony::audio;

struct dekophony_joc_rebuilder {
    rebuild::Rebuilder impl;
};

struct dekophony_joc_output {
    audio::ObjectAudioFrame storage;
    audio::abi::FrameWriter writer;
    dekophony_object_frame frame{};
};

namespace {

dekophony::Status diagnostic_error(const char* message) {
    return dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "core", message);
}

void fill_emdf_info(const dekophony::emdf::Container& container, dekophony_emdf_info* out) {
    std::memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(dekophony_emdf_info);
    out->struct_version = DEKOPHONY_EMDF_INFO_VERSION;
    out->start_bit = static_cast<std::uint32_t>(container.start_bit);
    out->container_bytes = static_cast<std::uint32_t>(container.raw_size);
    out->payload_count = static_cast<std::uint32_t>(container.payload_count);
    for (std::size_t i = 0; i < container.payload_count; ++i) {
        out->payloads[i].id = container.payloads[i].id;
        out->payloads[i].sample_offset = container.payloads[i].sample_offset;
        out->payloads[i].bit_offset = static_cast<std::uint32_t>(container.payloads[i].bit_offset);
        out->payloads[i].size = static_cast<std::uint32_t>(container.payloads[i].size);
    }
}

}  // namespace

using dekophony::Status;
using dekophony::module_api::invoke;
using dekophony::module_api::invalid;

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_joc_abi_version(void) {
    return DEKOPHONY_JOC_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_joc_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}

int32_t DEKOPHONY_CALL dekophony_joc_create(
    double gain_db, uint32_t threads, uint32_t delay, uint64_t limit, uint32_t lock_phase,
    dekophony_joc_rebuilder** out) {
    return invoke([&] {
        if (!out) { return invalid("missing JOC session destination"); }
        *out = nullptr;
        auto session = std::make_unique<dekophony_joc_rebuilder>();
        auto status = session->impl.open({gain_db, threads, delay, limit, lock_phase != 0});
        if (status.ok()) { *out = session.release(); }
        return status;
    });
}

void DEKOPHONY_CALL dekophony_joc_destroy(dekophony_joc_rebuilder* session) { delete session; }

int32_t DEKOPHONY_CALL dekophony_joc_push_metadata(
    dekophony_joc_rebuilder* session, const uint8_t* data, size_t size) {
    return invoke([&] {
        if (!session || (!data && size)) { return invalid("invalid JOC metadata input"); }
        return session->impl.push_metadata({data, size});
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_finish_metadata(dekophony_joc_rebuilder* session) {
    return invoke([&] { return session ? session->impl.finish_metadata() : invalid("missing JOC session"); });
}

uint32_t DEKOPHONY_CALL dekophony_joc_ready(const dekophony_joc_rebuilder* session) {
    return session && session->impl.ready();
}

uint32_t DEKOPHONY_CALL dekophony_joc_layout(const dekophony_joc_rebuilder* session) {
    return session ? static_cast<uint32_t>(session->impl.layout()) : 0;
}

int32_t DEKOPHONY_CALL dekophony_joc_get_stats(
    const dekophony_joc_rebuilder* session, dekophony_joc_statistics* out) {
    return invoke([&] {
        if (!session || !out) { return invalid("missing JOC session or statistics"); }
        const auto& stats = session->impl.stats();
        out->frames = stats.frames;
        out->oamd_payloads = stats.oamd_payloads;
        out->missing_joc_frames = stats.missing_joc_frames;
        out->truncated_joc_frames = stats.truncated_joc_frames;
        out->objects_clamped_frames = stats.objects_clamped_frames;
        out->bad_parameter_band_frames = stats.bad_parameter_band_frames;
        out->bad_offset_ts_frames = stats.bad_offset_ts_frames;
        out->trailing_data_frames = stats.trailing_data_frames;
        out->extra_container_frames = stats.extra_container_frames;
        out->chanmap_pair_mismatch_frames = stats.chanmap_pair_mismatch_frames;
        out->bed_mask_mismatch_frames = stats.bed_mask_mismatch_frames;
        out->last_object_count = stats.last_object_count;
        out->last_clipgain = stats.last_clipgain;
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_output_create(dekophony_joc_output** out) {
    return invoke([&] {
        if (!out) { return invalid("missing JOC output destination"); }
        *out = nullptr;
        *out = new dekophony_joc_output;
        return Status::success();
    });
}

void DEKOPHONY_CALL dekophony_joc_output_destroy(dekophony_joc_output* output) { delete output; }

int32_t DEKOPHONY_CALL dekophony_joc_rebuild(
    dekophony_joc_rebuilder* session, const dekophony_core_pcm_frame* pcm, dekophony_joc_output* output) {
    return invoke([&] {
        if (!session || !pcm || !output) { return invalid("missing JOC session, PCM or output"); }
        output->frame = {};
        const auto status = session->impl.rebuild_view(audio::borrow_pcm(*pcm), output->storage);
        if (!status.ok()) { return status; }
        dekophony_object_frame frame{};
        const auto code = output->writer.write(output->storage.view(), frame);
        if (code != DEKOPHONY_OK) { return Status::fail(code, "joc", "cannot expose object frame"); }
        output->frame = frame;
        return Status::success();
    });
}

const dekophony_object_frame* DEKOPHONY_CALL dekophony_joc_output_frame(const dekophony_joc_output* output) {
    return output && output->frame.pcm_planar ? &output->frame : nullptr;
}

int32_t DEKOPHONY_CALL dekophony_joc_inspect(
    const uint8_t* data, size_t size, uint64_t index, dekophony_joc_summary* summary, uint32_t* present) {
    return invoke([&] {
        if (!data || !summary || !present) { return invalid("invalid metadata inspection arguments"); }
        std::optional<rebuild::MetadataSummary> result;
        auto status = rebuild::inspect_metadata({data, size}, index, result);
        *present = result.has_value();
        if (result) {
            *summary = {result->payload_count, result->object_count, result->oamd_object_count, result->clipgain};
        }
        return status;
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_probe_trim(
    const uint8_t* data, size_t size, dekophony_program_trim* trim, uint32_t* present) {
    return invoke([&] {
        if (!data || !trim || !present) { return invalid("invalid trim arguments"); }
        const auto value = rebuild::probe_trim({data, size});
        *present = value.has_value();
        if (value) { audio::abi::detail::copy_trim(*trim, *value); }
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_describe_bed(
    const dekophony_joc_output* output, const char** name, uint32_t* channels) {
    return invoke([&] {
        if (!output || !name || !channels) { return invalid("invalid bed description arguments"); }
        *name = nullptr;
        *channels = 0;
        if (output->frame.metadata) {
            if (const auto bed = rebuild::describe_bed(output->storage.metadata->program)) {
                *name = bed->name;
                *channels = bed->channels;
            }
        }
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_parse_id14(const std::uint8_t* payload, std::size_t payload_size,
    dekophony_frame_params* out_params) {
    return invoke([&] {
        if (payload == nullptr || out_params == nullptr || payload_size == 0) {
            return diagnostic_error("dekophony_parse_id14 requires a non-empty payload and an output struct");
        }
        return dekophony::joc::parse_id14(payload, payload_size, out_params, nullptr);
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_parse_eac3_frame(const std::uint8_t* frame, std::size_t frame_size,
    dekophony_frame_params* out_params, dekophony_emdf_info* out_emdf) {
    return invoke([&] {
        if (frame == nullptr || out_params == nullptr || frame_size == 0) {
            return diagnostic_error("dekophony_parse_eac3_frame requires a frame and an output struct");
        }
        dekophony::emdf::Container container;
        const dekophony::Status status =
            dekophony::joc::parse_eac3_frame(frame, frame_size, out_params, &container, nullptr);
        if (!status.ok()) {
            return status;
        }
        if (out_emdf != nullptr) {
            fill_emdf_info(container, out_emdf);
        }
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_extract_payload(const std::uint8_t* frame, std::size_t frame_size,
    const dekophony_emdf_payload_info* payload, std::uint8_t* out,
    std::size_t out_capacity, std::size_t* out_size) {
    return invoke([&] {
        if (frame == nullptr || payload == nullptr || out_size == nullptr) {
            return diagnostic_error("dekophony_extract_payload requires frame, payload and out_size");
        }
        *out_size = payload->size;
        if (out == nullptr) {
            return Status::success();
        }
        if (out_capacity < payload->size) {
            return diagnostic_error("dekophony_extract_payload output buffer too small");
        }
        dekophony::emdf::Payload entry;
        entry.id = payload->id;
        entry.sample_offset = payload->sample_offset;
        entry.bit_offset = payload->bit_offset;
        entry.size = payload->size;
        std::vector<std::uint8_t> bytes;
        const dekophony::Status status = dekophony::emdf::extract_payload_bytes(frame, frame_size, entry, &bytes);
        if (!status.ok()) {
            return status;
        }
        if (!bytes.empty()) {
            std::memcpy(out, bytes.data(), bytes.size());
        }
        *out_size = bytes.size();
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_joc_check_id14_padding(const std::uint8_t* payload, std::size_t payload_size,
    std::uint32_t* out_trailing_bits) {
    return invoke([&] {
        if (payload == nullptr || payload_size == 0) {
            return diagnostic_error("dekophony_check_id14_padding requires a payload");
        }
        return dekophony::joc::check_id14_padding(payload, payload_size, out_trailing_bits);
    });
}

const dekophony_joc_legacy_v6* DEKOPHONY_CALL dekophony_joc_legacy(void) {
    static const dekophony_joc_legacy_v6 api{
        &ejoc_abi_version,
        &ejoc_build_info,
        &ejoc_renderer_create,
        &ejoc_renderer_destroy,
        &ejoc_renderer_reset,
        &ejoc_renderer_set_threads,
        &ejoc_renderer_thread_count,
        &ejoc_renderer_last_error,
        &ejoc_renderer_process,
        &ejoc_renderer_render_frame,
    };
    return &api;
}

}  // extern "C"
