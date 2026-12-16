#include "dekophony_multichannel_pcm.h"

#include <memory>

#include "dekophony/multichannel_pcm.h"
#include "dekophony/object_audio_abi.h"
#include "foundation/module_api.h"

struct dekophony_pcm_source {
    dekophony::multichannel::PcmSource impl;
    dekophony::audio::ObjectAudioFrame frame;
    dekophony::audio::abi::FrameWriter writer;
};

using dekophony::Status;
using dekophony::module_api::invoke;
using dekophony::module_api::invalid;

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_abi_version(void) {
    return DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_multichannel_pcm_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}

const char* DEKOPHONY_CALL dekophony_multichannel_pcm_layout(uint32_t index, uint32_t* channels) {
    const auto layouts = dekophony::multichannel::layouts();
    if (index >= layouts.size()) { return nullptr; }
    if (channels) { *channels = static_cast<uint32_t>(layouts[index].channels.size()); }
    return layouts[index].name.data();
}

uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_channels(const char* name) {
    const auto* layout = name ? dekophony::multichannel::find_layout(name) : nullptr;
    return layout ? static_cast<uint32_t>(layout->channels.size()) : 0;
}

int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_create(
    const char* layout, uint32_t channels, double gain_db,
    const dekophony_pcm_position* positions, uint32_t position_count, dekophony_pcm_source** out) {
    return invoke([&] {
        if (!out || (position_count && !positions) || position_count > 7) {
            return invalid("invalid multichannel source or positions");
        }
        *out = nullptr;
        dekophony::multichannel::Options options;
        if (layout) { options.layout = layout; }
        options.channels = channels;
        options.gain_db = gain_db;
        for (uint32_t i = 0; i < position_count; ++i) {
            options.positions.push_back({positions[i].x, positions[i].y, positions[i].z});
        }
        auto source = std::make_unique<dekophony_pcm_source>();
        auto status = source->impl.open(options);
        if (status.ok()) { *out = source.release(); }
        return status;
    });
}

int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_push(
    dekophony_pcm_source* source, const float* interleaved, uint64_t sample_count) {
    return invoke([&] {
        if (!source || (sample_count && !interleaved)) { return invalid("missing PCM input"); }
        const auto channels = source->impl.layout()->channels.size();
        if (sample_count > PTRDIFF_MAX / sizeof(float) / channels) { return invalid("PCM input too large"); }
        return source->impl.push({interleaved, static_cast<std::size_t>(sample_count) * channels});
    });
}

int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_finish(dekophony_pcm_source* source) {
    return invoke([&] { return source ? source->impl.finish() : invalid("missing PCM source"); });
}

uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_ready(const dekophony_pcm_source* source) {
    return source && source->impl.ready();
}

int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_pull(
    dekophony_pcm_source* source, dekophony_object_frame* frame) {
    return invoke([&] {
        if (!source || !frame) { return invalid("missing PCM source or frame"); }
        auto status = source->impl.pull(source->frame);
        if (!status.ok()) { return status; }
        const auto code = source->writer.write(source->frame.view(), *frame);
        return code == DEKOPHONY_OK ? Status::success() : Status::fail(code, "pcm", "invalid PCM frame");
    });
}

int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_reset(dekophony_pcm_source* source) {
    return invoke([&] {
        if (!source) { return invalid("missing PCM source"); }
        source->impl.reset();
        return Status::success();
    });
}

void DEKOPHONY_CALL dekophony_multichannel_pcm_destroy(dekophony_pcm_source* source) {
    delete source;
}

}  // extern "C"
