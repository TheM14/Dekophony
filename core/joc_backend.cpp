#include "joc_backend.h"

#include "dekophony/object_audio_abi.h"
#include "foundation/module_client.h"

namespace dekophony::joc_backend {
namespace {

Status result(std::int32_t code) { return module_status(code, dekophony_joc_last_error); }

}  // namespace

Status Rebuilder::open(const rebuild::Options& options) {
    session_.reset();
    if (dekophony_joc_abi_version() != DEKOPHONY_JOC_ABI_VERSION) {
        return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "joc", "JOC ABI version mismatch");
    }
    dekophony_joc_rebuilder* session = nullptr;
    auto status = result(dekophony_joc_create(options.gain_db, options.native_threads,
        options.object_delay_samples, options.frame_limit, options.lock_initial_phase, &session));
    if (status.ok()) { session_.reset(session); }
    return status;
}

Status Rebuilder::push_metadata(std::span<const std::uint8_t> bytes) {
    return result(dekophony_joc_push_metadata(session_.get(), bytes.data(), bytes.size()));
}

Status Rebuilder::finish_metadata() {
    return result(dekophony_joc_finish_metadata(session_.get()));
}

audio::CoreLayout Rebuilder::layout() const {
    return static_cast<audio::CoreLayout>(dekophony_joc_layout(session_.get()));
}

Status Rebuilder::rebuild_view(const audio::CorePcmView& pcm, Output& output) {
    if (!output.output_) {
        dekophony_joc_output* buffer = nullptr;
        auto status = result(dekophony_joc_output_create(&buffer));
        if (!status.ok()) { return status; }
        output.output_.reset(buffer);
    }
    const auto input = audio::borrow_pcm(pcm);
    auto status = result(dekophony_joc_rebuild(session_.get(), &input, output.output_.get()));
    if (!status.ok()) { return status; }
    const auto* frame = output.frame();
    if (dekophony_object_frame_validate(frame) != DEKOPHONY_OK || frame->object_count != DEKOPHONY_MAX_OBJECTS ||
        frame->frame_samples != DEKOPHONY_FRAME_SAMPLES ||
        frame->pcm_count != DEKOPHONY_OUTPUT_CHANNELS * DEKOPHONY_FRAME_SAMPLES ||
        frame->pts_samples != pcm.pts_samples) {
        return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "joc", "invalid reconstructed frame");
    }
    return status;
}

dekophony_joc_statistics Rebuilder::stats() const {
    dekophony_joc_statistics stats{};
    dekophony_joc_get_stats(session_.get(), &stats);
    return stats;
}

std::optional<rebuild::BedDescription> Output::describe_bed() const {
    const char* name = nullptr;
    std::uint32_t channels = 0;
    if (dekophony_joc_describe_bed(output_.get(), &name, &channels) != DEKOPHONY_OK || !name) {
        return std::nullopt;
    }
    return rebuild::BedDescription{name, channels};
}

Status inspect_metadata(std::span<const std::uint8_t> bytes, std::uint64_t index,
                        std::optional<dekophony_joc_summary>& summary) {
    dekophony_joc_summary value{};
    std::uint32_t present = 0;
    auto status = result(dekophony_joc_inspect(bytes.data(), bytes.size(), index, &value, &present));
    if (status.ok() && present) { summary = value; }
    else { summary.reset(); }
    return status;
}

std::optional<audio::ProgramTrim> probe_trim(std::span<const std::uint8_t> bytes) {
    dekophony_program_trim trim{};
    std::uint32_t present = 0;
    if (dekophony_joc_probe_trim(bytes.data(), bytes.size(), &trim, &present) != DEKOPHONY_OK || !present) {
        return std::nullopt;
    }
    audio::ProgramTrim value{};
    audio::abi::detail::copy_trim(value, trim);
    return value;
}

}  // namespace dekophony::joc_backend
