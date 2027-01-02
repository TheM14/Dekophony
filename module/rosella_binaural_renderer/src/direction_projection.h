#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

#include "filterbank_types.h"

namespace dekophony::hrtf {

inline constexpr int kDirectionTerms = 36;

// One model, one source direction. Rows are (band, real/imaginary).
// A single sign must relate the entire right column to the left column,
// including every imaginary component. This says nothing about ear delays,
// phase or distance weights, which are still evaluated separately.
class SharedProjection {
public:
    void prepare(std::span<const double> left, std::span<const double> right, double offset) {
        enabled_ = false;
        rows_.clear();
        weights_.clear();
        if (offset != 0.0 || left.size() != kRows * kDirectionTerms || right.size() != left.size()) {
            return;
        }

        std::array<bool, kRows> active{};
        for (int term = 0; term < kDirectionTerms; ++term) {
            bool same = true;
            bool opposite = true;
            for (std::size_t row = 0; row < kRows; ++row) {
                const auto i = index(row, term);
                if (!std::isfinite(left[i]) || !std::isfinite(right[i])) { return; }
                same &= right[i] == left[i];
                opposite &= right[i] == -left[i];
                active[row] |= left[i] != 0.0;
            }
            if (!same && !opposite) { return; }
            negate_[term] = !same;
        }
        for (std::size_t row = 0; row < kRows; ++row) {
            if (active[row]) { rows_.push_back(row); }
        }
        if (rows_.empty()) { return; }
        weights_.reserve(rows_.size() * kDirectionTerms);
        for (int term = 0; term < kDirectionTerms; ++term) {
            for (auto row : rows_) { weights_.push_back(left[index(row, term)]); }
        }
        enabled_ = true;
    }

    bool enabled() const { return enabled_; }

    // Outputs start at zero. Transpose only the independent rows; both sums
    // visit terms in the original order. All-zero rows stay at zero.
    void apply(const double* basis, Complex* left, Complex* right) const {
        alignas(64) double l[kRows]{}, r[kRows]{};
        const auto n = rows_.size();
        for (int term = 0; term < kDirectionTerms; ++term) {
            const double* column = weights_.data() + n * term;
            const double factor = basis[term];
            if (negate_[term]) {
                for (std::size_t i = 0; i < n; ++i) {
                    const double product = column[i] * factor;
                    l[i] += product;
                    r[i] -= product;
                }
            } else {
                for (std::size_t i = 0; i < n; ++i) {
                    const double product = column[i] * factor;
                    l[i] += product;
                    r[i] += product;
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            reinterpret_cast<double*>(left)[rows_[i]] = l[i];
            reinterpret_cast<double*>(right)[rows_[i]] = r[i];
        }
    }

private:
    static constexpr std::size_t kRows = 2 * kHybridBands;
    static std::size_t index(std::size_t row, int term) {
        return (row / 2 * kDirectionTerms + term) * 2 + row % 2;
    }

    bool enabled_ = false;
    std::array<bool, kDirectionTerms> negate_{};
    std::vector<std::size_t> rows_;
    std::vector<double> weights_;  // [term][active row]
};

}  // namespace dekophony::hrtf
