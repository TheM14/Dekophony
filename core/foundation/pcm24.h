#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace dekophony::io {

// Keep the existing float32 clipping and truncation for all three writers.
// NaN follows the reference's INT32_MIN cast (low 24 bits are zero).
inline std::uint32_t pcm24_bits(float sample) {
    const float value = std::clamp(sample, -1.0f, 1.0f) * 8388607.0f;
    const auto scaled = std::isfinite(value) ? static_cast<std::int32_t>(value)
                                             : std::numeric_limits<std::int32_t>::min();
    return static_cast<std::uint32_t>(scaled);
}

}  // namespace dekophony::io
