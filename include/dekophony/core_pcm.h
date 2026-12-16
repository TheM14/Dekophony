#pragma once

#include <cstdint>
#include <vector>

namespace dekophony::audio {

inline constexpr std::uint32_t kSampleRate = 48000;
inline constexpr std::uint32_t kFrameSamples = 1536;

// In order of appearance in a sample. Extra height channels retain the
// identity of the pair actually carried by the dependent substream.
enum class CoreLayout {
    Unknown,
    Surround51,  // L R C LFE Ls Rs
    Rear71,      // L R C LFE Lrs Rrs Ls Rs
    Height512,   // L R C LFE Ls Rs Vhl Vhr
    Top512,      // L R C LFE Ls Rs Lts Rts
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

struct CorePcmFrame {
    CoreLayout layout = CoreLayout::Unknown;
    std::uint32_t sample_rate = kSampleRate;
    std::uint64_t pts_samples = 0;
    std::vector<float> interleaved;

    bool valid() const {
        return sample_rate == kSampleRate && channels(layout) != 0 &&
               pts_samples % kFrameSamples == 0 &&
               interleaved.size() == kFrameSamples * channels(layout);
    }
};

}  // namespace dekophony::audio
