// RIFF/WAVE reader for PCM input to either renderer. Supports 16/24/32-bit
// integer, 32/64-bit float, including WAVE_FORMAT_EXTENSIBLE.
#pragma once

#include <cstdint>
#include <istream>
#include <optional>
#include <string>
#include <vector>

#include "foundation/status.h"

namespace dekophony::io {

struct WavAudio {
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
    std::vector<float> samples;  // interleaved
};

// Forward-only RIFF/RF64 reader. A pipe may use an all-ones data size.
// Headerless f32le uses the same reader with an explicit channel count.
class PcmReader {
public:
    explicit PcmReader(std::istream& input) : input_(input) {}
    Status open_wav(bool pipe);
    void open_f32le(std::uint16_t channels);
    Status read(std::size_t frames, std::vector<float>& block);
    std::uint32_t rate() const { return rate_; }
    std::uint16_t channels() const { return channels_; }

private:
    std::istream& input_;
    std::optional<std::uint64_t> remaining_;
    std::uint32_t rate_ = 0;
    std::uint16_t channels_ = 0, format_ = 0, bits_ = 0, align_ = 0;
    std::vector<std::uint8_t> bytes_;
};

Status read_wav_file(const std::string& path, WavAudio* out);

}  // namespace dekophony::io
