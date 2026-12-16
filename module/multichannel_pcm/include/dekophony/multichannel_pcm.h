#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::multichannel {

// Normalized room coordinates: right, front, up. All axes are in [-1, 1].
struct Position {
    double x, y, z;
};

struct Channel {
    std::string_view label;
    bool lfe;
    Position position;  // ignored for LFE
};

struct Layout {
    std::string_view name;
    std::span<const Channel> channels;  // interleaved input order
};

// The descriptors and their channel lists have static storage duration.
std::span<const Layout> layouts();
const Layout* find_layout(std::string_view name, std::uint32_t channels = 0);

struct Options {
    std::string_view layout = "auto";  // borrowed only during open()
    std::uint32_t channels = 0;        // required for auto, checked when nonzero
    std::uint32_t sample_rate = audio::kSampleRate;
    double gain_db = 0;
    std::vector<Position> positions;    // optional, one per non-LFE channel, in order
};

class PcmSource {
public:
    Status open(const Options& options);
    void reset();  // keep the layout, discard input, restart at sample zero
    const Layout* layout() const { return layout_; }

    // One sample per channel makes a complete interleaved sample group.
    // A successful push copies all groups. finish() makes a short tail readable.
    Status push(std::span<const float> interleaved);
    Status finish();
    bool ready() const;
    Status pull(audio::ObjectAudioFrame& output);

private:
    const Layout* layout_ = nullptr;
    float gain_ = 1.0f;
    std::vector<std::uint32_t> plane_by_channel_;
    audio::Scene scene_;
    std::vector<float> pending_;
    std::size_t read_offset_ = 0;
    std::uint64_t pts_ = 0;
    bool finished_ = false;
};

}  // namespace dekophony::multichannel
