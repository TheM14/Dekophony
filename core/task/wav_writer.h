// Port of src/speaker_wav.py.

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "foundation/status.h"
#include "dekophony_core.h"

namespace dekophony::telemetry { class EventBus; }

namespace dekophony::io {

// Resolve clipping before creating the output file. File tasks also report
// the warning through their event sink.
Status select_wav_format(std::uint32_t requested, std::uint32_t action, double peak,
                         std::uint64_t over_unity_frames, std::uint32_t* actual,
                         telemetry::EventBus* bus = nullptr);

enum class SampleFormat { Float32, Int24 };

struct WavInfo {
    SampleFormat format = SampleFormat::Float32;
    std::uint32_t bits_per_sample = 32;
    std::uint32_t bytes_per_sample = 4;
    std::uint32_t block_align = 0;
    std::uint64_t data_bytes = 0;
    bool rf64 = false;
};

// Interleaved WAV packing. The master writers share the quantizer in pcm24.h.
//   trunc(clip(v, -1, 1) * 8388607.0f) with the low three bytes written LE.
// NaN follows NumPy's float->int cast (INT32_MIN) so that the C++ conversion is
// never undefined; the reference passes it through unguarded (plan TD-3.11).
void pack_int24(const float* interleaved, std::size_t frames, std::size_t channels,
                std::string* out);

class WavWriter {
public:
    WavWriter() = default;
    ~WavWriter();

    WavWriter(const WavWriter&) = delete;
    WavWriter& operator=(const WavWriter&) = delete;

    // A pipe has no final duration. Reserve space to upgrade RIFF to RF64
    // without shifting the audio when the actual size is known at finalize().
    static constexpr std::uint64_t kUnknownFrames = UINT64_MAX;
    Status open(const std::string& path, std::uint32_t channels, std::uint32_t rate,
                SampleFormat format, std::uint64_t total_frames);

    Status write(const float* interleaved, std::size_t frames);

    Status finalize();

    const WavInfo& info() const { return info_; }
    std::uint64_t frames_written() const { return frames_written_; }

private:
    Status write_header(std::uint64_t frames);
    std::FILE* file_ = nullptr;
    std::string path_;
    WavInfo info_;
    std::uint32_t channels_ = 0;
    std::uint32_t rate_ = 0;
    std::uint64_t total_frames_ = 0;
    std::uint64_t frames_written_ = 0;
    bool finalized_ = false;
};

}  // namespace dekophony::io
