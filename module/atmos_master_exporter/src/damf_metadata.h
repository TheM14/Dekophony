#pragma once

#include <array>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

#include "bed_layout.h"
#include "dekophony/object_audio.h"

namespace dekophony::atmos {

void write_damf_manifest(std::ostream& out, const std::string& filename, const BedLayout& bed);

class DamfMetadata {
public:
    void submit(const audio::ObjectAudioFrameView& frame);
    std::uint64_t write(std::ostream& out, const BedLayout& bed, std::int64_t samples,
                        BinauralMode binaural_mode) const;

private:
    struct State {
        double xyz[3] = {0, 1, 0};
        double gain = 1;
        double size = 0;
        double importance = 1;
        std::uint8_t zone = 0;
        bool active = true;
        bool snap = false;
        bool elevation = true;
        bool bypass = false;

        bool operator==(const State& other) const;
    };
    struct Change {
        std::int64_t start;
        std::uint32_t ramp;
        State target;
    };
    std::array<std::vector<Change>, kObjectCount> tracks_;
};

}  // namespace dekophony::atmos
