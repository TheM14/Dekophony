#include "decoder_internal.h"

#include <complex>

namespace dekophony::eac3::detail {
namespace {

using Complex = std::complex<double>;

// In-place radix-2. Neither direction normalizes the output.
template <int Sign, std::size_t N> void fft(std::array<Complex, N>& z) {
    static const auto roots = [] {
        std::array<Complex, N / 2> r{};
        for (std::size_t i = 0; i < N / 2; ++i) { r[i] = std::polar(1., Sign * 2 * pi * double(i) / N); }
        return r;
    }();
    for (std::size_t i = 1, j = 0; i < N; ++i) {
        std::size_t bit = N / 2;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j |= bit;
        if (j > i) { std::swap(z[i], z[j]); }
    }
    for (std::size_t h = 1; h < N; h *= 2) {
        for (std::size_t base = 0; base < N; base += 2 * h) {
            for (std::size_t j = 0; j < h; ++j) {
                const auto t = z[base + h + j] * roots[j * (N / (2 * h))];
                z[base + h + j] = z[base + j] - t;
                z[base + j] += t;
            }
        }
    }
}

template <int M> void inverse(const double* x, int stride, int delay, double* out) {
    // DCT-IV on paired even / reversed odd coefficients. The delay and
    // time reversal belong to the MDCT basis, not to the overlap buffer.
    static const auto rotation = [] {
        std::array<Complex, M / 2> r{};
        for (int i = 0; i < M / 2; ++i) { r[i] = std::polar(1., pi * (i + .125) / M); }
        return r;
    }();
    std::array<Complex, M / 2> z;
    for (int j = 0; j < M / 2; ++j) {
        z[j] = Complex(x[(M - 1 - 2 * j) * stride], x[2 * j * stride]) * rotation[j];
    }
    fft<1>(z);
    double d[M];
    for (int j = 0; j < M / 2; ++j) {
        const auto value = z[j] * rotation[j];
        d[2 * j] = value.imag();
        d[M - 1 - 2 * j] = -value.real();
    }
    for (int n = 0; n < 2 * M; ++n) {
        const int t = n + delay;
        out[n] = t < M ? -d[t] : t < 2 * M ? d[2 * M - 1 - t] : d[t - 2 * M];
    }
}

double angle(const Rotation& r, int j, int k) {
    if (!r.interpolate || r.bands.size() == 1) { return r.coordinates[j].angle; }
    auto center = [&](int b) { return (r.bands[b].lo + r.bands[b].hi - 1) * .5; };
    const int i = std::clamp(j - (k < center(j)), 0, int(r.bands.size()) - 2);
    const double a = r.coordinates[i].angle;
    double delta = r.coordinates[i + 1].angle - a;
    if (delta > 1) {
        delta -= 2;
    } else if (delta < -1) {
        delta += 2;
    }
    return a + delta * (k - center(i)) / (center(i + 1) - center(i));
}

}  // namespace

const Window& window() {
    static const auto kbd = [] {
        Window w{};
        double total = 0;
        for (int j = 0; j <= 256; ++j) {
            const double t = (j - 128) / 128.;
            const double a = (1 - t * t) * (25 * pi * pi / 4);
            double term = 1, p = 1;
            for (int i = 1; term > p * 1e-17; ++i) {
                term *= a / (i * i);
                p += term;
            }
            total += p;
            w[j] = total;
        }
        for (int n = 0; n < 256; ++n) { w[n] = w[511 - n] = std::sqrt(w[n] / total); }
        return w;
    }();
    return kbd;
}

Window synthesis(const Spectrum& x, bool switched) {
    Window result;
    if (switched) {
        inverse<128>(x.data(), 2, 0, result.data());
        inverse<128>(x.data() + 1, 2, 128, result.data() + 256);
    } else {
        inverse<256>(x.data(), 1, 128, result.data());
    }
    const auto& w = window();
    for (int n = 0; n < 512; ++n) { result[n] *= w[n]; }
    return result;
}

double Random::uniform() {
    state = 6364136223846793005ULL * state + 1442695040888963407ULL;
    return (2 * double(state >> 40) + 1 - 16777216.) / std::sqrt(281474976710655.);
}

Noise::Noise(std::uint64_t id) : spx{3 * id + 2}, phase{3 * id + 3} {
    for (auto& x : fixed) { x = phase.uniform(); }
}

// ATSC A/52:2018 Annex E 3.5.5. The local TDAC sum precedes the final
// PCM factor of two. In particular, a unit, zero-angle band projects to U/2.
void rotate(Spectrum& x, const Rotation& r, const Window& before, const Window* after, Noise& noise) {
    std::array<Complex, 512> z;
    for (int n = 0; n < 512; ++n) {
        const double adjacent = n < 256 ? before[256 + n] : after ? (*after)[n - 256] : 0;
        z[n] = ((adjacent + r.signal[n]) * window()[n] / 512) * std::polar(1., -pi * n / 512);
    }
    fft<-1>(z);
    for (int j = 0; j < int(r.bands.size()); ++j) {
        const auto& c = r.coordinates[j];
        const double scale = c.amplitude * (r.transient ? 1 : 1 + .38 * c.chaos);
        const double random = r.transient ? noise.phase.uniform() : 0;
        for (int k = r.bands[j].lo; k < r.bands[j].hi; ++k) {
            const double turn = angle(r, j, k) + c.chaos * (r.transient ? random : noise.fixed[k]);
            const double projection = 2 * pi * 128.5 * (k + .5) / 512;
            x[k] = -2 * scale * (z[k] * std::polar(1., pi * std::remainder(turn, 2.) - projection)).real();
        }
    }
}

double attenuation(int code, int index) {
    return std::round(1e9 * std::exp2(-(code + 1) * (index + 1) / 15.)) / 1e9;
}

void extend(Spectrum& x, const Expansion& spx, Random& noise) {
    const int base = spx.bands.front().lo, end = spx.bands.back().hi;
    std::array<bool, 17> seam{};
    double rms[17]{};
    int source = spx.source;
    const int count = int(spx.bands.size());
    for (int j = 0; j < count; ++j) {
        const auto [lo, hi] = spx.bands[j];
        if (source + hi - lo > base) {
            source = spx.source;
            seam[j] = true;
        }
        double energy = 0;
        for (int k = lo; k < hi; ++k) {
            if (source == base) { source = spx.source; }
            x[k] = x[source++];
            energy += x[k] * x[k];
        }
        rms[j] = std::sqrt(energy / (hi - lo));
    }
    if (spx.attenuation >= 0) {
        for (int j = 0; j < count; ++j) {
            if (j && !seam[j]) { continue; }
            for (int i = -2; i <= 2; ++i) {
                x[spx.bands[j].lo + i] *= attenuation(spx.attenuation, 2 - std::abs(i));
            }
        }
    }
    for (int j = 0; j < count; ++j) {
        const auto [lo, hi] = spx.bands[j];
        const double rho = std::clamp(.5 * (lo + hi) / end - spx.blend / 32., 0., 1.);
        const double tone = std::sqrt(1 - rho), random = std::sqrt(3 * rho) * rms[j];
        for (int k = lo; k < hi; ++k) { x[k] = spx.gain[j] * (tone * x[k] + random * noise.uniform()); }
    }
}

}  // namespace dekophony::eac3::detail
