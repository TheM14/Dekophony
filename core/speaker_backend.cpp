#include "speaker_backend.h"

#include "dekophony/object_audio_abi.h"
#include "dekophony_equal_power.h"
#include "foundation/module_client.h"

namespace dekophony::speaker_backend {
namespace {

Status result(std::int32_t code) {
    return module_status(code, dekophony_equal_power_last_error);
}

class Session final : public Renderer {
public:
    Status open(const speaker::Options& options) override {
        if (dekophony_equal_power_abi_version() != DEKOPHONY_EQUAL_POWER_ABI_VERSION) {
            return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "render", "speaker ABI version mismatch");
        }
        auto name = options.layout;
        dekophony_program_trim trim{};
        if (options.initial_trim) { audio::abi::detail::copy_trim(trim, *options.initial_trim); }
        dekophony_equal_power_renderer* renderer = nullptr;
        const auto status = result(dekophony_equal_power_create(
            name.c_str(), options.metadata_offset ? &*options.metadata_offset : nullptr,
            options.initial_trim ? &trim : nullptr, &renderer));
        if (!status.ok()) { return status; }
        renderer_.reset(renderer);
        name_ = std::move(name);
        const char* const* channels = nullptr;
        const auto count = dekophony_equal_power_layout(name_.c_str(), &channels);
        layout_ = {name_, {channels, count}};
        return Status::success();
    }

    const speaker::Layout* layout() const override { return renderer_ ? &layout_ : nullptr; }
    std::uint32_t output_channels() const override {
        return static_cast<std::uint32_t>(layout_.channels.size());
    }
    Status reset() override { return result(dekophony_equal_power_reset(renderer_.get())); }
    Status render(const audio::ObjectAudioFrame& frame, std::vector<double>& out) override {
        return render_view(frame.view(), out);
    }
    Status render_view(const audio::ObjectAudioFrameView& frame, std::vector<double>& out) override {
        dekophony_object_frame input{};
        const auto code = writer_.write(frame, input);
        if (code != DEKOPHONY_OK) { return Status::fail(code, "render", "invalid object frame"); }
        return render_frame(input, out);
    }
    Status render_frame(const dekophony_object_frame& frame, std::vector<double>& out) override {
        if (!output_channels() || frame.frame_samples > out.max_size() / output_channels()) {
            return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "render", "invalid speaker output size");
        }
        out.resize(static_cast<std::size_t>(frame.frame_samples) * output_channels());
        return result(dekophony_equal_power_render(renderer_.get(), &frame, out.data(), out.size()));
    }

private:
    std::string name_;
    speaker::Layout layout_;
    audio::abi::FrameWriter writer_;
    std::unique_ptr<dekophony_equal_power_renderer, decltype(&dekophony_equal_power_destroy)>
        renderer_{nullptr, dekophony_equal_power_destroy};
};

}  // namespace

bool supports_layout(std::string_view name) {
    return dekophony_equal_power_layout(std::string(name).c_str(), nullptr) != 0;
}

Status create(const speaker::Options& options, std::unique_ptr<Renderer>& session) {
    auto candidate = std::make_unique<Session>();
    auto status = candidate->open(options);
    if (status.ok()) { session = std::move(candidate); }
    return status;
}

}  // namespace dekophony::speaker_backend
