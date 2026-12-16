#include "speaker_backend.h"

#include "dekophony/object_audio_abi.h"
#include "foundation/module_client.h"

namespace dekophony::speaker_backend {
namespace {

Status result(std::int32_t code) {
    return module_status(code, dekophony_equal_power_last_error);
}

}  // namespace

Status Renderer::open(const speaker::Options& options) {
    if (dekophony_equal_power_abi_version() != DEKOPHONY_EQUAL_POWER_ABI_VERSION) {
        return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "render", "speaker ABI version mismatch");
    }
    dekophony_program_trim trim{};
    if (options.initial_trim) { audio::abi::detail::copy_trim(trim, *options.initial_trim); }
    dekophony_equal_power_renderer* renderer = nullptr;
    auto status = result(dekophony_equal_power_create(
        options.layout.c_str(), options.metadata_offset ? &*options.metadata_offset : nullptr,
        options.initial_trim ? &trim : nullptr, &renderer));
    if (status.ok()) {
        renderer_.reset(renderer);
        channels_ = dekophony_equal_power_layout(options.layout.c_str(), nullptr);
    }
    return status;
}

Status Renderer::reset() { return result(dekophony_equal_power_reset(renderer_.get())); }

Status Renderer::render_frame(const dekophony_object_frame& frame, std::vector<double>& out) {
    if (!channels_ || frame.frame_samples > out.max_size() / channels_) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "render", "invalid speaker output size");
    }
    out.resize(static_cast<std::size_t>(frame.frame_samples) * channels_);
    return result(dekophony_equal_power_render(renderer_.get(), &frame, out.data(), out.size()));
}

bool supports_layout(std::string_view name) {
    return dekophony_equal_power_layout(std::string(name).c_str(), nullptr) != 0;
}

Status create(const speaker::Options& options, std::unique_ptr<Renderer>& session) {
    auto candidate = std::make_unique<Renderer>();
    auto status = candidate->open(options);
    if (status.ok()) { session = std::move(candidate); }
    return status;
}

}  // namespace dekophony::speaker_backend
