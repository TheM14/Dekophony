#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "dekophony_core_pcm.h"

namespace dekophony::audio {

inline constexpr std::uint32_t kSampleRate = 48000;
inline constexpr std::uint32_t kFrameSamples = 1536;

// In order of appearance in a sample. Extra height channels retain the
// identity of the pair actually carried by the dependent substream.
enum class CoreLayout {
    Unknown = 0,
    Surround51 = DEKOPHONY_CORE_PCM_51,
    Rear71 = DEKOPHONY_CORE_PCM_REAR_71,
    Height512 = DEKOPHONY_CORE_PCM_HEIGHT_512,
    Top512 = DEKOPHONY_CORE_PCM_TOP_512,
};

constexpr std::uint32_t channels(CoreLayout layout) {
    switch (layout) {
    case CoreLayout::Surround51: return 6;
    case CoreLayout::Rear71:
    case CoreLayout::Height512:
    case CoreLayout::Top512: return 8;
    default: return 0;
    }
}

struct CorePcmView {
    CoreLayout layout = CoreLayout::Unknown;
    std::uint32_t sample_rate = kSampleRate;
    std::uint64_t pts_samples = 0;
    std::span<const float> interleaved;

    bool valid() const {
        return sample_rate == kSampleRate && channels(layout) != 0 &&
               pts_samples % kFrameSamples == 0 &&
               interleaved.size() == kFrameSamples * channels(layout);
    }
};

struct CorePcmFrame {
    CoreLayout layout = CoreLayout::Unknown;
    std::uint32_t sample_rate = kSampleRate;
    std::uint64_t pts_samples = 0;
    std::vector<float> interleaved;

    CorePcmView view() const & { return {layout, sample_rate, pts_samples, interleaved}; }
    CorePcmView view() const && = delete;
    bool valid() const { return view().valid(); }
};

inline dekophony_core_pcm_frame borrow_pcm(const CorePcmView& frame) {
    return {sizeof(dekophony_core_pcm_frame), DEKOPHONY_CORE_PCM_ABI_VERSION,
            static_cast<std::uint32_t>(frame.layout), frame.sample_rate, frame.pts_samples,
            kFrameSamples, static_cast<std::uint32_t>(frame.interleaved.size()), frame.interleaved.data()};
}

inline CorePcmView borrow_pcm(const dekophony_core_pcm_frame& frame) {
    if (frame.struct_size != sizeof(frame) || frame.abi_version != DEKOPHONY_CORE_PCM_ABI_VERSION ||
        !frame.interleaved || frame.frame_samples != kFrameSamples ||
        frame.layout < DEKOPHONY_CORE_PCM_51 || frame.layout > DEKOPHONY_CORE_PCM_TOP_512 ||
        frame.value_count != channels(static_cast<CoreLayout>(frame.layout)) * kFrameSamples) {
        return {};
    }
    return {static_cast<CoreLayout>(frame.layout), frame.sample_rate, frame.pts_samples,
            {frame.interleaved, frame.value_count}};
}

}  // namespace dekophony::audio
