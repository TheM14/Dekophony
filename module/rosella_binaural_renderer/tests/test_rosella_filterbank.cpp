#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

#include "direction_projection.h"
#include "fft.h"
#include "public_filterbank.h"
#include "rosella_bank.h"
#include "captured_filterbank.h"
#include "rosella_filterbank_vectors.h"

namespace {

int failures = 0;

void check(bool passed, const char* name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

using dekophony::hrtf::Complex;
using dekophony::hrtf::PublicFilterbank;
using dekophony::hrtf::RosellaBank;
using dekophony::hrtf::RosellaBankKind;
using dekophony::hrtf::CapturedFilterbank;

template <typename Value, typename Expected>
void check_samples(const std::vector<Value>& actual, const Expected& expected, const char* name) {
    for (const auto& sample : expected) {
        check(std::abs(actual.at(sample.index) - sample.value) < 1e-10, name);
    }
}

// Independent two-transform reference for every Public band, including the
// ten polyphase taps. A partial final tile exercises history across calls.
void test_public_modulation() {
    using namespace dekophony::hrtf;
    constexpr std::size_t channels = 3, slots = 27;
    const auto& tables = public_filterbank_tables();
    PublicFilterbank bank(tables, channels);
    std::vector<double> x(slots * channels * kQmfHop);
    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = (static_cast<int>((37 * i + 23) % 257) - 128) / 128.0;
    }
    std::vector<Complex> actual, last;
    bank.analyze_qmf(x, 16, &actual);
    bank.analyze_qmf(std::span(x).subspan(16 * channels * kQmfHop), slots - 16, &last);
    actual.insert(actual.end(), last.begin(), last.end());
    check(actual.size() == x.size(), "packed QMF output shape");
    constexpr double pi = std::numbers::pi;
    for (std::size_t t = 0; t < slots; ++t) {
        for (std::size_t c = 0; c < channels; ++c) {
            std::array<Complex, 128> even{}, odd{};
            for (int p = 0; p < kQmfBands; ++p) {
                double e = 0, o = 0;
                for (std::size_t lag = 0; lag <= t && lag < 10; ++lag) {
                    (lag % 2 == 0 ? e : o) += x[((t - lag) * channels + c) * kQmfHop + p] *
                                              tables.qmf_analysis[p * 10 + lag];
                }
                const auto phase = std::polar(1.0, -pi * p / 128.0);
                even[p] = e * phase;
                odd[p] = o * phase;
            }
            dsp::fft_radix2(&even, false);
            dsp::fft_radix2(&odd, false);
            for (int k = 0; k < kQmfBands; ++k) {
                const auto post = std::polar(1.0, -3.0 * (k + 0.5) * pi / 128.0);
                const auto ref = odd[k] * post + even[k] * post * Complex(0, k % 2 ? -1 : 1);
                check(std::abs(ref - actual.at((t * channels + c) * kQmfBands + k)) < 1e-13,
                      "packed QMF agrees with both 128-point branches");
            }
        }
    }
}

void test_public_synthesis() {
    using namespace dekophony::hrtf;
    auto tables = public_filterbank_tables();
    PublicFilterbank bank(tables, 1);
    // Force the general sparse map by adding a zero coefficient.
    tables.hybrid_indices.insert(tables.hybrid_indices.end(), {0, 0, 0, 0});
    tables.hybrid_values.push_back(0);
    ++tables.hybrid_count;
    PublicFilterbank general(tables, 1);
    constexpr std::size_t rows = 11;  // One eight-row block and three single rows.
    std::vector<Complex> input(rows * kHybridBands), folded, ref;
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = {std::sin(0.3 * i), std::cos(0.7 * i)};
    }
    bank.synthesize_hybrid(input, rows, &folded);
    general.synthesize_hybrid(input, rows, &ref);
    check(folded == ref, "hybrid collapse preserves the component map");
    std::vector<double> actual;
    bank.synthesize_qmf(folded, rows, &actual);
    std::vector<double> basis(rows * 64 * 4);
    for (std::size_t row = 0; row < rows; ++row) {
        for (std::size_t out = 0; out < 64 * 4; ++out) {
            double sum = 0;
            for (std::size_t tap = 0; tap < 128; ++tap) {
                const auto x = folded[row * 64 + tap / 2];
                sum += (tap % 2 ? x.imag() : x.real()) * tables.qmf_basis[out * 128 + tap];
            }
            basis[row * 64 * 4 + out] = sum;
        }
    }
    for (std::size_t row = 0; row < rows; ++row) {
        for (std::size_t band = 0; band < 64; ++band) {
            double expected = 0;
            for (std::size_t lag = 0; lag <= row && lag < 10; ++lag) {
                double sum = 0;
                for (std::size_t rank = 0; rank < 4; ++rank) {
                    sum += basis[((row - lag) * 64 + band) * 4 + rank] *
                           tables.qmf_taps[(band * 10 + lag) * 4 + rank];
                }
                expected += sum;
            }
            check(actual.at(row * 64 + band) == expected, "synthesis retains scalar tap order");
        }
    }
}

void test_shared_projection() {
    using namespace dekophony::hrtf;
    SharedProjection shared;
    std::vector<double> l(2 * kHybridBands * kDirectionTerms), r(l.size());
    std::array<double, kDirectionTerms> x;
    for (int j = 0; j < kDirectionTerms; ++j) { x[j] = std::cos(j * 0.37); }
    for (std::size_t i = 0; i < l.size(); ++i) {
        const auto term = (i / 2) % kDirectionTerms;
        if (i / (2 * kDirectionTerms) == 1) { continue; }  // a completely empty band
        l[i] = std::sin(0.7 * i);
        r[i] = term % 2 ? -l[i] : l[i];
    }
    shared.prepare(l, r, 0.0);
    check(shared.enabled(), "exact column parity permits shared projection");
    Complex a[kHybridBands]{}, b[kHybridBands]{};
    shared.apply(x.data(), a, b);
    for (int band = 0; band < kHybridBands; ++band) {
        Complex left{}, right{};
        for (int j = 0; j < kDirectionTerms; ++j) {
            const auto i = (band * kDirectionTerms + j) * 2;
            left += Complex(l[i], l[i + 1]) * x[j];
            right += Complex(r[i], r[i + 1]) * x[j];
        }
        check(a[band] == left && b[band] == right, "shared projection equals independent dot products");
    }
    shared.prepare(l, r, std::numeric_limits<double>::min());
    check(!shared.enabled(), "nonzero ear offset requires independent bases");
    shared.prepare(l, r, 0.0);
    const double last = r.back();
    r.back() = -last;
    shared.prepare(l, r, 0.0);
    check(!shared.enabled(), "one inconsistent imaginary sign invalidates a column");
    r.back() = std::nextafter(last, 0.0);
    shared.prepare(l, r, 0.0);
    check(!shared.enabled(), "one ULP cannot be treated as symmetry");
    r.back() = last;
    shared.prepare(l, std::span(r).first(r.size() - 1), 0.0);
    check(!shared.enabled(), "reject incomplete fields");
    l.back() = r.back() = std::numeric_limits<double>::infinity();
    shared.prepare(l, r, 0.0);
    check(!shared.enabled(), "non-finite fields cannot share products");
}

void test_reference_and_streaming() {
    constexpr std::size_t slots = 24;
    constexpr std::size_t channels = 2;
    std::vector<double> input(slots * channels * 64);
    for (std::size_t index = 0; index < input.size(); ++index) {
        input[index] = (static_cast<int>((index * 37 + 11) % 257) - 128) / 128.0;
    }
    CapturedFilterbank bank(channels);
    std::vector<Complex> qmf, hybrid, folded;
    std::vector<double> time;
    bank.analyze_qmf(input, slots, &qmf);
    bank.analyze_hybrid(qmf, slots, &hybrid);
    check_samples(qmf, rosella_test_vectors::kAnalysis, "analysis reference");
    check_samples(hybrid, rosella_test_vectors::kHybrid, "hybrid reference");

    std::vector<Complex> synthetic(slots * channels * 77);
    for (std::size_t index = 0; index < synthetic.size(); ++index) {
        synthetic[index] = Complex((static_cast<int>((index * 17 + 3) % 101) - 50) / 64.0,
                                   (static_cast<int>((index * 13 + 7) % 97) - 48) / 64.0);
    }
    bank.synthesize_hybrid(synthetic, slots, &folded);
    bank.synthesize_qmf(folded, slots, &time);
    check_samples(folded, rosella_test_vectors::kFold, "fold reference");
    check_samples(time, rosella_test_vectors::kSynthesis, "synthesis reference");

    for (int repeat = 0; repeat < 2; ++repeat) {
        bank.reset();
        std::vector<Complex> joined_qmf, joined_hybrid, joined_folded;
        std::vector<double> joined_time;
        std::size_t first = 0;
        for (const std::size_t count : {0u, 1u, 7u, 0u, 3u, 13u}) {
            std::vector<double> part_input(input.begin() + first * channels * 64,
                                           input.begin() + (first + count) * channels * 64);
            std::vector<Complex> part_synthetic(synthetic.begin() + first * channels * 77,
                                                synthetic.begin() +
                                                    (first + count) * channels * 77);
            std::vector<Complex> part_qmf, part_hybrid, part_folded;
            std::vector<double> part_time;
            bank.analyze_qmf(part_input, count, &part_qmf);
            bank.analyze_hybrid(part_qmf, count, &part_hybrid);
            bank.synthesize_hybrid(part_synthetic, count, &part_folded);
            bank.synthesize_qmf(part_folded, count, &part_time);
            joined_qmf.insert(joined_qmf.end(), part_qmf.begin(), part_qmf.end());
            joined_hybrid.insert(joined_hybrid.end(), part_hybrid.begin(), part_hybrid.end());
            joined_folded.insert(joined_folded.end(), part_folded.begin(), part_folded.end());
            joined_time.insert(joined_time.end(), part_time.begin(), part_time.end());
            first += count;
        }
        check(joined_qmf == qmf, "analysis chunk/reset invariance");
        check(joined_hybrid == hybrid, "hybrid chunk/reset invariance");
        check(joined_folded == folded, "fold chunk/reset invariance");
        check(joined_time == time, "synthesis chunk/reset invariance");
    }

    for (std::size_t channel = 0; channel < channels; ++channel) {
        CapturedFilterbank mono(1);
        std::vector<double> mono_input;
        for (std::size_t slot = 0; slot < slots; ++slot) {
            const auto first = input.begin() + (slot * channels + channel) * 64;
            mono_input.insert(mono_input.end(), first, first + 64);
        }
        std::vector<Complex> mono_qmf, mono_hybrid;
        mono.analyze_qmf(mono_input, slots, &mono_qmf);
        mono.analyze_hybrid(mono_qmf, slots, &mono_hybrid);
        for (std::size_t slot = 0; slot < slots; ++slot) {
            check(std::equal(mono_hybrid.begin() + slot * 77, mono_hybrid.begin() + (slot + 1) * 77,
                             hybrid.begin() + (slot * channels + channel) * 77),
                  "channel isolation");
        }
    }
}

void test_latency() {
    CapturedFilterbank bank(1);
    std::vector<double> impulse(64 * 64);
    impulse[0] = 1.0;
    std::vector<Complex> qmf, hybrid;
    std::vector<double> output;
    bank.analyze_qmf(impulse, 64, &qmf);
    bank.analyze_hybrid(qmf, 64, &hybrid);
    bank.synthesize_hybrid(hybrid, 64, &qmf);
    bank.synthesize_qmf(qmf, 64, &output);
    const auto peak = std::max_element(output.begin(), output.end(), [](double left, double right) {
        return std::abs(left) < std::abs(right);
    });
    check(peak - output.begin() == CapturedFilterbank::kLatencySamples, "roundtrip latency");
    check(std::abs(*peak - 0.999989847495873) < 1e-10, "roundtrip gain");
}

// One pass of the four half-steps, split into the given slot counts; the
// concatenation is what a single call with the total count produces.
struct BankTrace {
    std::vector<Complex> qmf;
    std::vector<Complex> hybrid;
    std::vector<Complex> folded;
    std::vector<double> time;
};

BankTrace run_bank(RosellaBank& bank, const std::vector<double>& hops,
                   const std::vector<Complex>& synthetic, const std::vector<std::size_t>& chunks,
                   std::size_t channels) {
    BankTrace trace;
    std::size_t first = 0;
    for (const std::size_t count : chunks) {
        const std::vector<double> part_hops(hops.begin() + first * channels * 64,
                                            hops.begin() + (first + count) * channels * 64);
        const std::vector<Complex> part_synthetic(
            synthetic.begin() + first * channels * 77,
            synthetic.begin() + (first + count) * channels * 77);
        std::vector<Complex> qmf, hybrid, folded;
        std::vector<double> time;
        bank.analyze_qmf(part_hops, count, &qmf);
        bank.analyze_hybrid(qmf, count, &hybrid);
        bank.synthesize_hybrid(part_synthetic, count, &folded);
        bank.synthesize_qmf(folded, count, &time);
        trace.qmf.insert(trace.qmf.end(), qmf.begin(), qmf.end());
        trace.hybrid.insert(trace.hybrid.end(), hybrid.begin(), hybrid.end());
        trace.folded.insert(trace.folded.end(), folded.begin(), folded.end());
        trace.time.insert(trace.time.end(), time.begin(), time.end());
        first += count;
    }
    return trace;
}

bool same_trace(const BankTrace& left, const BankTrace& right) {
    return left.qmf == right.qmf && left.hybrid == right.hybrid &&
           left.folded == right.folded && left.time == right.time;
}

void test_bank_selection() {
    constexpr std::size_t slots = 24;
    constexpr std::size_t channels = 2;
    std::vector<double> hops(slots * channels * 64);
    for (std::size_t index = 0; index < hops.size(); ++index) {
        hops[index] = (static_cast<int>((index * 37 + 11) % 257) - 128) / 128.0;
    }
    std::vector<Complex> synthetic(slots * channels * 77);
    for (std::size_t index = 0; index < synthetic.size(); ++index) {
        synthetic[index] = Complex((static_cast<int>((index * 17 + 3) % 101) - 50) / 64.0,
                                   (static_cast<int>((index * 13 + 7) % 97) - 48) / 64.0);
    }

    // The selector is only a choice of implementation: each kind must reproduce
    // exactly what its own class computes, and the two banks must stay separate.
    std::vector<Complex> public_hybrid;
    std::vector<Complex> captured_hybrid;
    for (const RosellaBankKind kind : {RosellaBankKind::Public, RosellaBankKind::Captured}) {
        std::vector<Complex> direct_qmf, direct_hybrid;
        if (kind == RosellaBankKind::Public) {
            PublicFilterbank bank(dekophony::hrtf::public_filterbank_tables(), channels);
            bank.analyze_qmf(hops, slots, &direct_qmf);
            bank.analyze_hybrid(direct_qmf, slots, &direct_hybrid);
        } else {
            CapturedFilterbank bank(channels);
            bank.analyze_qmf(hops, slots, &direct_qmf);
            bank.analyze_hybrid(direct_qmf, slots, &direct_hybrid);
        }
        std::unique_ptr<RosellaBank> selected = RosellaBank::create(kind, channels);
        std::vector<Complex> selected_qmf, selected_hybrid;
        selected->analyze_qmf(hops, slots, &selected_qmf);
        selected->analyze_hybrid(selected_qmf, slots, &selected_hybrid);
        check(selected_qmf == direct_qmf, "selector analysis matches the bank");
        check(selected_hybrid == direct_hybrid, "selector hybrid matches the bank");
        if (kind == RosellaBankKind::Public) {
            public_hybrid = selected_hybrid;
        } else {
            captured_hybrid = selected_hybrid;
        }

        BankTrace whole;
        {
            std::unique_ptr<RosellaBank> fresh = RosellaBank::create(kind, channels);
            whole = run_bank(*fresh, hops, synthetic, {slots}, channels);
        }
        check(whole.qmf == selected_qmf, "whole chunk analysis");
        check(whole.hybrid == selected_hybrid, "whole chunk hybrid");
        for (int repeat = 0; repeat < 2; ++repeat) {
            std::unique_ptr<RosellaBank> split = RosellaBank::create(kind, channels);
            const BankTrace parts =
                run_bank(*split, hops, synthetic, {0u, 5u, 0u, 7u, 12u}, channels);
            check(same_trace(whole, parts), "chunk/reset invariance");
        }
    }
    check(public_hybrid != captured_hybrid, "the two banks produce different hybrid data");
}

// Distance from the impulse to the absolute peak of the analysis/synthesis
// roundtrip, which is the latency the runtime skips at the head of the stream.
std::size_t roundtrip_peak(RosellaBank& bank, std::size_t slots) {
    std::vector<double> impulse(slots * 64, 0.0);
    impulse[0] = 1.0;
    std::vector<Complex> qmf, hybrid;
    std::vector<double> output;
    bank.analyze_qmf(impulse, slots, &qmf);
    bank.analyze_hybrid(qmf, slots, &hybrid);
    bank.synthesize_hybrid(hybrid, slots, &qmf);
    bank.synthesize_qmf(qmf, slots, &output);
    const auto peak = std::max_element(output.begin(), output.end(), [](double left, double right) {
        return std::abs(left) < std::abs(right);
    });
    return static_cast<std::size_t>(peak - output.begin());
}

void test_bank_latency_and_reset() {
    check(dekophony::hrtf::rosella_bank_latency(RosellaBankKind::Public) ==
              static_cast<std::uint32_t>(dekophony::hrtf::PublicFilterbank::kLatencySamples),
          "public latency is the public filterbank latency");
    check(dekophony::hrtf::rosella_bank_latency(RosellaBankKind::Captured) ==
              static_cast<std::uint32_t>(CapturedFilterbank::kLatencySamples),
          "captured latency is the Rosella filterbank latency");
    check(dekophony::hrtf::rosella_bank_latency(RosellaBankKind::Public) == 961u,
          "public latency is 961 samples");
    check(dekophony::hrtf::rosella_bank_latency(RosellaBankKind::Captured) == 448u,
          "captured latency is 448 samples");
    for (const RosellaBankKind kind : {RosellaBankKind::Public, RosellaBankKind::Captured}) {
        std::unique_ptr<RosellaBank> bank = RosellaBank::create(kind, 1);
        const std::size_t first = roundtrip_peak(*bank, 64);
        check(first == dekophony::hrtf::rosella_bank_latency(kind), "bank roundtrip latency");
        bank->reset();
        check(roundtrip_peak(*bank, 64) == first, "bank reset restores the startup delay");
    }
}

}

int main() {
    test_public_modulation();
    test_public_synthesis();
    test_shared_projection();
    test_reference_and_streaming();
    test_latency();
    test_bank_selection();
    test_bank_latency_and_reset();
    std::printf("Rosella filterbank: %d failures\n", failures);
    return failures == 0 ? 0 : 1;
}
