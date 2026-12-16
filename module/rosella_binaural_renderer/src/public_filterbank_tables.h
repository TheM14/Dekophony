#pragma once

#include <cstdint>
#include <vector>

namespace joc::hrtf {

inline constexpr int kHybridBands = 77;

// Built-in 64-band QMF and 77-band hybrid tables, stored in C order.
struct PublicFilterbankTables {
    std::vector<double> qmf_analysis;
    std::vector<double> hybrid_low;
    std::vector<std::int16_t> hybrid_indices;
    std::vector<double> hybrid_values;
    std::vector<double> qmf_basis;
    std::vector<double> qmf_taps;
    std::uint32_t hybrid_count = 0;
};

const PublicFilterbankTables& public_filterbank_tables();

}  // namespace joc::hrtf
