#include "decoder_internal.h"
#include "eac3_tables.h"

namespace dekophony::eac3::detail {
namespace {

constexpr auto edges = [] {
    std::array<int, 51> result{};
    for (int j = 0; j < 50; ++j) {
        result[j + 1] = result[j] + (j < 28 ? 1 : j < 35 ? 3 : j < 41 ? 6 : j < 45 ? 12 : 24);
    }
    return result;
}();
static_assert(edges.back() == 253);

constexpr auto band = [] {
    Bins result{};
    for (int j = 0; j < 50; ++j) {
        for (int k = edges[j]; k < edges[j + 1]; ++k) { result[k] = j; }
    }
    return result;
}();

template <std::size_t N> constexpr auto pointers(const int (&starts)[N]) {
    std::array<int, 64> result{};
    int p = 0;
    for (int i = 0; i < 64; ++i) {
        if (p + 1 < static_cast<int>(N) && starts[p + 1] == i) { ++p; }
        result[i] = p;
    }
    return result;
}

constexpr auto normal = pointers({0, 1, 6, 8, 11, 13, 15, 19, 23, 27, 31, 35, 39, 43, 47, 55});
constexpr auto hybrid = pointers({0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 15, 19, 23, 27, 31, 35, 39, 43, 47, 55});

constexpr int widths[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16};

double scalar(Bits& bits, int m, int shift) {
    const int w = m - shift;
    const int q = signed_value(bits.get(w), w);
    int v = m;
    int code = q;
    if (shift) {
        if (q != -(1 << (w - 1))) { return std::ldexp(double(q), 1 - m); }
        v = m - (shift == 1);
        code = signed_value(bits.get(v), v);
    } else {
        bits.require(q != -(1 << (m - 1)), "asymmetric GAQ code");
    }
    const auto [a, b] = gaq_coefficients(m, 1 << shift, code < 0);
    return std::ldexp(double(code), 1 - v) * (1 + a / 32768.0) + b / 32768.0;
}

}  // namespace

const std::array<int, 256>& log_add() {
    static const auto table = [] {
        Bins values{};
        constexpr double scale = 1280.0 / 6;
        for (int i = 0; i < 256; ++i) {
            values[i] = static_cast<int>(std::floor(scale * std::log10(1 + std::pow(10., -2 * i / scale))));
        }
        return values;
    }();
    return table;
}

std::array<int, 6> partitions(int code) {
    std::array<int, 6> result{};
    int start = 0;
    for (int i = 1; i <= 6; ++i) {
        if (i == 6 || (code & (32 >> i))) {
            const int length = i - start;
            result[start] = length == 1 ? 3 : length <= 3 ? 2 : 1;
            start = i;
        }
    }
    return result;
}

int Grouped::take(Bits& bits, int base, int digits, int width) {
    if (!remaining) {
        code = bits.get(width);
        remaining = digits;
        divisor = digits == 3 ? base * base : digits == 2 ? base : 1;
        bits.require(code < base * divisor, "reserved grouped digit");
    }
    const int digit = code / divisor;
    code %= divisor;
    divisor /= base;
    --remaining;
    return digit;
}

void read_exponents(Bits& bits, Channel& c, int strategy) {
    const int repeat = 1 << (strategy - 1);
    int value = bits.get(4), k = c.first;
    if (k) {
        value *= 2;
        bits.require(value <= 24, "cplabsexp");
    } else {
        c.exponent[k++] = value;
    }
    Grouped group;
    while (k < c.end) {
        for (int i = 0; i < 3; ++i) {
            value += group.take(bits, 5, 3, 7) - 2;
            bits.require(value >= 0 && value <= 24, "differential exponent");
            for (int r = 0; r < repeat && k < c.end; ++r) { c.exponent[k++] = value; }
        }
    }
}

// ETSI 6.2.2. Each operation here is integer, including the rounded-down
// log sum. The accumulation must visit the bins in transmission order.
void allocate(Bits& bits, const Allocation& a, Channel& c, bool zero) {
    const int first = band[c.first], end = band[c.end - 1] + 1;
    int last = first;
    for (const auto& segment : c.delta) {
        last += segment.offset + segment.length;
        bits.require(last <= 50, "delta band overrun");
    }
    if (zero) {
        c.bap.fill(0);
        return;
    }
    Bins power{};
    int sum[50]{}, mask[50]{};
    const auto& log = log_add();
    for (int k = c.first; k < c.end; ++k) {
        const int p = power[k] = 3072 - 128 * c.exponent[k];
        int& acc = sum[band[k]];
        if (k == c.first || band[k] != band[k - 1]) {
            acc = p;
        } else {
            acc = std::max(acc, p) + log[std::min(255, std::abs(acc - p) / 2)];
        }
    }
    int fast = a.fast_leak, slow = a.slow_leak, compensation = 0;
    bool starting = first == 0;
    for (int j = first; j < end; ++j) {
        const int p = sum[j];
        if (first == 0 && j < 22) {
            if (j >= 20) {
                compensation = std::max(0, compensation - 128);
            } else if (j + 1 < end) {
                if (sum[j + 1] - p == 256) {
                    compensation = j < 7 ? 384 : 320;
                } else if (sum[j + 1] < p) {
                    compensation = std::max(0, compensation - 64);
                }
            }
        }
        int excitation;
        if (starting) {
            fast = p - c.fast_gain;
            slow = p - a.slow_gain;
            excitation = fast - compensation;
            if (j == 6 || (j >= 2 && j + 1 < end && p <= sum[j + 1])) { starting = false; }
        } else {
            fast = std::max(fast - a.fast_decay, p - c.fast_gain);
            slow = std::max(slow - a.slow_decay, p - a.slow_gain);
            excitation = std::max(fast - (j < 22 ? compensation : 0), slow);
        }
        mask[j] = std::max(hearing[a.rate][j >> int(a.half_rate)], excitation + std::max(0, a.knee - p) / 4);
    }
    int cursor = first;  // coupling offsets are relative to the first active band
    for (const auto& segment : c.delta) {
        cursor += segment.offset;
        for (int i = 0; i < segment.length; ++i) { mask[cursor++] += segment.adjustment; }
    }
    const int offset = 64 * (a.coarse - 15) + 4 * c.fine;
    const auto& table = c.aht ? hybrid : normal;
    for (int k = c.first; k < c.end; ++k) {
        const int v = std::max(0, mask[band[k]] - offset - a.floor);
        const int q = (v & 0x1fe0) + a.floor;
        c.bap[k] = table[std::clamp((power[k] - q) >> 5, 0, 63)];
    }
}

double Quantizer::read(Bits& bits, int bap) {
    if (!bap) { return 0; }
    if (bap <= 5) {
        constexpr int bases[] = {0, 3, 5, 7, 11, 15};
        constexpr int digits[] = {0, 3, 3, 1, 2, 1};
        constexpr int sizes[] = {0, 5, 7, 3, 7, 4};
        const int q = bases[bap];
        const int d = groups[bap].take(bits, q, digits[bap], sizes[bap]);
        return (2 * d + 1 - q) / double(q);
    }
    const int width = widths[bap - 4];
    return std::ldexp(double(signed_value(bits.get(width), width)), 1 - width);
}

Coefficients gaq_coefficients(int width, int gain, bool negative) {
    // E.2.6 specifies zero for both signs at HEBAP 19.
    if (width == 16) { return {}; }
    const int levels = 1 << width;
    const double step = gain == 1   ? 2.0 / (levels - 1)
                        : gain == 2 ? 1.0 / (levels / 2 - 1)
                                    : 1.5 / (levels - 1);
    const double a = step * (levels / (gain == 2 ? 4 : 2)) - 1;
    const double b = gain == 1 ? 0 : negative ? step - 1.0 / gain : 1.0 / gain;
    return {int(std::round(32768 * a)), int(std::round(32768 * b))};
}

void read_aht(Bits& bits, Channel& c) {
    const int mode = bits.get(2);
    Bins shift{};
    Grouped group;
    for (int k = c.first; k < c.end; ++k) {
        if (mode && c.bap[k] >= 8 && c.bap[k] <= (mode == 1 ? 11 : 16)) {
            shift[k] = mode == 3 ? group.take(bits, 3, 3, 5) : bits.get() * mode;
        }
    }
    static const auto inverse = [] {
        std::array<std::array<double, 6>, 6> d{};
        for (int b = 0; b < 6; ++b) {
            d[b][0] = 1;
            for (int j = 1; j < 6; ++j) { d[b][j] = std::sqrt(2.) * std::cos(pi * j * (2 * b + 1) / 12); }
        }
        return d;
    }();
    for (int k = c.first; k < c.end; ++k) {
        const int p = c.bap[k];
        if (!p) { continue; }  // noise is generated separately for each block
        double y[6];
        if (p < 8) {
            constexpr int sizes[] = {0, 2, 3, 4, 5, 7, 8, 9};
            constexpr int starts[] = {0, 0, 4, 12, 28, 60, 188, 444};
            const auto& row = codebook[starts[p] + bits.get(sizes[p])];
            for (int j = 0; j < 6; ++j) { y[j] = row[j] / 32768.; }
        } else {
            for (double& v : y) { v = scalar(bits, widths[p - 8], shift[k]); }
        }
        for (int b = 0; b < 6; ++b) {
            double v = 0;
            for (int j = 0; j < 6; ++j) { v += inverse[b][j] * y[j]; }
            c.transform[b][k] = v;
        }
    }
}

}  // namespace dekophony::eac3::detail
