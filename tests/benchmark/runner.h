#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>

#include "dekophony/call.h"
#include "dekophony/error.h"

namespace bench {

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string(__FILE__) + "(" + std::to_string(__LINE__) + ") " #expr); } while (false)

constexpr unsigned frame_samples = 1536;
constexpr unsigned frames = 80;
constexpr unsigned samples = frames * frame_samples;

// Keep the owner and its deallocator together, including on a failed check.
template<class T>
auto own(T* value, void (DEKOPHONY_CALL *destroy)(T*)) {
    CHECK(value);
    return std::unique_ptr<T, decltype(destroy)>(value, destroy);
}

using Version = uint32_t (DEKOPHONY_CALL *)();
void identify(Version version, uint32_t expected_abi, const char* expected_path);

// Validate the workload once before timing. Keep API status checks in every pass,
// but leave waveform scans, fingerprints and signal generation out of the timer.
template<class Work>
void measure(const char* label, unsigned count, Work run) {
    using Clock = std::chrono::steady_clock;
    run(true);
    std::array<double, 3> times{};
    for (double& ms : times) {
        const auto start = Clock::now();
        run(false);
        ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    std::sort(times.begin(), times.end());
    std::printf("%s | %u samples/channel at 48000 Hz | median %.3f ms (%.3f..%.3f, n=3)\n",
                label, count, times[1], times[0], times[2]);
}

// Mean square for one plane or one channel of an interleaved buffer.
template<class T>
double power(const T* data, std::size_t count, std::size_t stride = 1) {
    CHECK(data && count);
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double value = data[i * stride];
        CHECK(std::isfinite(value));
        sum += value * value;
    }
    CHECK(std::isfinite(sum));
    return sum / count;
}

}  // namespace bench
