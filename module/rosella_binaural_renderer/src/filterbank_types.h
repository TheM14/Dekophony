#pragma once

#include <complex>

namespace dekophony::hrtf {

using Complex = std::complex<double>;

// Both banks replace the three lowest QMF bands with 16 hybrid bands.
inline constexpr int kQmfBands = 64;
inline constexpr int kQmfHop = 64;
inline constexpr int kLowHybridBands = 16;
inline constexpr int kHybridBands = 77;
static_assert(kHybridBands == kQmfBands - 3 + kLowHybridBands);

}  // namespace dekophony::hrtf
