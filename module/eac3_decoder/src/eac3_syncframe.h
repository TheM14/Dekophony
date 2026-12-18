#pragma once

#include "dekophony/eac3_raw.h"
#include "dekophony/eac3_reader.h"

#include <array>
#include <cstdint>
#include <span>

namespace dekophony::eac3::detail {

struct Timing {
    int rate = 0, count = 0;
};

inline Timing timing(const Frame& f, Standard standard) {
    constexpr int rates[] = {48000, 44100, 32000};
    constexpr int counts[] = {1, 2, 3, 6};
    const int code = f.data[4] >> 6, subcode = (f.data[4] >> 4) & 3;
    if (code < 3) { return {rates[code], f.codec ? counts[subcode] : 6}; }
    if (standard == Standard::Atsc2018 && subcode < 3) { return {rates[subcode] / 2, 6}; }
    return {};
}

inline bool valid_crc(std::span<const std::uint8_t> data, bool ac3) {
    static constexpr auto table = [] {
        std::array<unsigned, 256> values{};
        for (unsigned i = 0; i < 256; ++i) {
            unsigned r = i << 8;
            for (int j = 0; j < 8; ++j) { r = ((r << 1) & 65535) ^ ((r & 32768) ? 0x8005 : 0); }
            values[i] = r;
        }
        return values;
    }();
    const std::size_t split = ac3 ? 2 * (data.size() / 4 + data.size() / 16) : 0;
    unsigned r = 0;
    for (std::size_t i = 2; i < data.size(); ++i) {
        if (i == split && r != 0) { return false; }
        r = ((r << 8) & 65535) ^ table[(r >> 8) ^ data[i]];
    }
    return r == 0;
}

}  // namespace dekophony::eac3::detail
