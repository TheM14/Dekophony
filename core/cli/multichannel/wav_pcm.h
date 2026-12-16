// RIFF/WAVE reader for PCM input to either renderer. Supports 16/24/32-bit
// integer, 32/64-bit float, including WAVE_FORMAT_EXTENSIBLE.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "foundation/status.h"

namespace dekophony::io {

struct WavAudio {
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
    std::vector<float> samples;  // interleaved
};

Status read_wav_file(const std::string& path, WavAudio* out);

}  // namespace dekophony::io
