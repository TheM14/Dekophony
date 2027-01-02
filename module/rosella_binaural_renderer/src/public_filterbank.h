#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

#include "filterbank_types.h"
#include "public_filterbank_tables.h"

namespace dekophony::hrtf {

class PublicFilterbank {
public:
    static constexpr int kLatencySamples = 961;

    PublicFilterbank(const PublicFilterbankTables& tables, std::size_t channels);
    ~PublicFilterbank();
    PublicFilterbank(const PublicFilterbank&) = delete;
    PublicFilterbank& operator=(const PublicFilterbank&) = delete;

    void reset();

    // Full-rate [slots*64, channels] -> hybrid [slots, channels, 77].
    void analyze_full_rate(const std::vector<double>& samples, std::size_t slots,
                           std::vector<Complex>* hybrid);
    // Hybrid [slots, channels, 77] -> full-rate [slots*64, channels].
    void synthesize_full_rate(const std::vector<Complex>& hybrid, std::size_t slots,
                              std::vector<double>* time);

    // The stateful half-steps, in the order the reference runs them.
    void analyze_qmf(std::span<const double> hops, std::size_t slots,
                     std::vector<Complex>* qmf);
    void analyze_hybrid(const std::vector<Complex>& qmf, std::size_t slots,
                        std::vector<Complex>* hybrid);
    void synthesize_hybrid(const std::vector<Complex>& hybrid, std::size_t slots,
                           std::vector<Complex>* qmf);
    void synthesize_qmf(const std::vector<Complex>& qmf, std::size_t slots,
                        std::vector<double>* time);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dekophony::hrtf
