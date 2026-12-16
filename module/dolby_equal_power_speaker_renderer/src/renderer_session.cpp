#include "dekophony/dolby_equal_power_speaker.h"

#include <limits>
#include <utility>

#include "foundation/stages.h"
#include "scene_renderer.h"

namespace dekophony::dolby_equal_power {

struct Renderer::Impl {
    const speaker::Layout* layout = nullptr;
    LayoutInfo info;
    SceneRenderer scene_renderer;
    std::optional<std::uint32_t> offset;
    std::optional<audio::ProgramTrim> initial_trim;
    std::optional<audio::ProgramTrim> trim;
    ejoc_speaker_controls controls{};
    std::uint64_t next_sample = 0;

    Status set_trim(const std::optional<audio::ProgramTrim>& value) {
        auto status = parameters_from_oamd(value ? &*value : nullptr, info, &controls);
        if (status.ok()) { trim = value; }
        return status;
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;

Status Renderer::open(const speaker::Options& options) {
    auto state = std::make_unique<Impl>();
    state->layout = find_layout(options.layout);
    if (!state->layout || !layout_by_name(options.layout.c_str(), &state->info)) {
        return Status::fail(DEKOPHONY_ERR_LAYOUT_UNSUPPORTED, stage::kRender,
                            "unknown speaker layout: " + options.layout);
    }
    state->offset = options.metadata_offset;
    state->initial_trim = options.initial_trim;
    auto status = state->scene_renderer.configure(state->info);
    if (status.ok()) { status = state->set_trim(state->initial_trim); }
    if (status.ok()) { impl_ = std::move(state); }
    return status;
}

const speaker::Layout* Renderer::layout() const { return impl_ ? impl_->layout : nullptr; }

std::uint32_t Renderer::output_channels() const {
    return impl_ ? impl_->info.channel_count : 0;
}

Status Renderer::reset() {
    if (!impl_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "speaker renderer is not open");
    }
    impl_->next_sample = 0;
    auto status = impl_->scene_renderer.reset();
    return status.ok() ? impl_->set_trim(impl_->initial_trim) : status;
}

Status Renderer::render(const audio::ObjectAudioFrame& frame, std::vector<double>& output) {
    return render_view(frame.view(), output);
}

Status Renderer::render_view(const audio::ObjectAudioFrameView& frame, std::vector<double>& output) {
    return process(frame, &output, {});
}

Status Renderer::render_into(const audio::ObjectAudioFrameView& frame, std::span<double> output) {
    return process(frame, nullptr, output);
}

Status Renderer::process(const audio::ObjectAudioFrameView& frame, std::vector<double>* owned,
                         std::span<double> output) {
    if (!impl_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kRender, "speaker renderer is not open");
    }
    auto& state = *impl_;
    if (!frame.valid() || frame.pts_samples != state.next_sample ||
        frame.pts_samples > std::numeric_limits<std::uint64_t>::max() - frame.frame_samples ||
        frame.frame_samples > (owned ? owned->max_size() : output.size()) / output_channels()) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender,
                            "invalid speaker frame or discontinuous sample position");
    }
    const auto offset = state.offset.value_or(frame.object_delay_samples);
    if (frame.metadata) {
        if (offset > frame.frame_samples) {
            return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender,
                                "speaker metadata offset exceeds frame length");
        }
        // Custom sources can bypass the bitstream parser. Check positions
        // before the size kernel uses them as table coordinates.
        for (const auto& object : frame.metadata->objects) {
            if (object.kind != audio::ObjectKind::kDynamic) { continue; }
            for (const auto& block : object.blocks) {
                const auto& v = block.render;
                if (v.qx < 0 || v.qx > 32767 || v.qy < 0 || v.qy > 32767 ||
                    v.qz < -32767 || v.qz > 32767 || v.divergence_q > 32767 ||
                    v.size_q[0] > 32767 || v.size_q[1] > 32767 || v.size_q[2] > 32767) {
                    return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kRender,
                                        "dynamic object attributes out of Q15 range");
                }
            }
        }
        if (frame.metadata->has_trim) {
            const auto status = state.set_trim(frame.metadata->trim);
            if (!status.ok()) { return status; }
        }
    }
    if (owned) {
        owned->resize(static_cast<std::size_t>(frame.frame_samples) * output_channels());
        output = *owned;
    }
    const auto status = state.scene_renderer.process_frame(
        frame, offset, state.controls, state.trim ? &*state.trim : nullptr, 0, output.data());
    if (status.ok()) { state.next_sample += frame.frame_samples; }
    return status;
}

}  // namespace dekophony::dolby_equal_power
