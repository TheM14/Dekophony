#include "dekophony/speaker_legacy.h"
#include "dekophony/dolby_equal_power_speaker.h"
#include "dekophony/object_audio_abi.h"
#include "foundation/module_api.h"

struct dekophony_equal_power_renderer {
    dekophony::dolby_equal_power::Renderer impl;
    dekophony::audio::abi::FrameReader reader;
};

using dekophony::Status;
using dekophony::module_api::invoke;
using dekophony::module_api::invalid;

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_equal_power_abi_version(void) {
    return DEKOPHONY_EQUAL_POWER_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_equal_power_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}

uint32_t DEKOPHONY_CALL dekophony_equal_power_layout(const char* name, const char* const** channels) {
    const auto* layout = name ? dekophony::dolby_equal_power::find_layout(name) : nullptr;
    if (channels) { *channels = layout ? layout->channels.data() : nullptr; }
    return layout ? static_cast<uint32_t>(layout->channels.size()) : 0;
}

int32_t DEKOPHONY_CALL dekophony_equal_power_create(
    const char* layout, const uint32_t* offset, const dekophony_program_trim* trim,
    dekophony_equal_power_renderer** out) {
    return invoke([&] {
        if (!out || !layout) { return invalid("missing speaker layout or output"); }
        *out = nullptr;
        dekophony::speaker::Options options;
        options.layout = layout;
        if (offset) { options.metadata_offset = *offset; }
        if (trim) { dekophony::audio::abi::detail::copy_trim(options.initial_trim.emplace(), *trim); }
        auto renderer = std::make_unique<dekophony_equal_power_renderer>();
        auto status = renderer->impl.open(options);
        if (status.ok()) { *out = renderer.release(); }
        return status;
    });
}

int32_t DEKOPHONY_CALL dekophony_equal_power_render(
    dekophony_equal_power_renderer* renderer, const dekophony_object_frame* frame,
    double* interleaved, uint64_t capacity_values) {
    return invoke([&] {
        if (!renderer || !interleaved || capacity_values > PTRDIFF_MAX / sizeof(double)) {
            return invalid("invalid speaker output");
        }
        dekophony::audio::ObjectAudioFrameView view;
        const auto code = renderer->reader.read(frame, view);
        if (code != DEKOPHONY_OK) { return Status::fail(code, "render", "invalid speaker input"); }
        return renderer->impl.render_into(view, {interleaved, static_cast<std::size_t>(capacity_values)});
    });
}

int32_t DEKOPHONY_CALL dekophony_equal_power_reset(dekophony_equal_power_renderer* renderer) {
    return invoke([&] { return renderer ? renderer->impl.reset() : invalid("missing speaker renderer"); });
}

void DEKOPHONY_CALL dekophony_equal_power_destroy(dekophony_equal_power_renderer* renderer) {
    delete renderer;
}

const dekophony_equal_power_legacy_v6* DEKOPHONY_CALL dekophony_equal_power_legacy(void) {
    static const dekophony_equal_power_legacy_v6 api{
        &ejoc_speaker_layout_channel_count,
        &ejoc_speaker_renderer_create,
        &ejoc_speaker_renderer_destroy,
        &ejoc_speaker_renderer_reset,
        &ejoc_speaker_renderer_last_error,
        &ejoc_speaker_renderer_process,
    };
    return &api;
}

}  // extern "C"
