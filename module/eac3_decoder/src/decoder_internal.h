#pragma once

#include "dekophony/eac3_raw.h"
#include "dekophony/eac3_reader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>
#include <numbers>
#include <optional>
#include <utility>

namespace dekophony::eac3::detail {

constexpr int lfe = 5, coupling = 6;
constexpr double pi = std::numbers::pi;
using Spectrum = std::array<double, 256>;
using Window = std::array<double, 512>;
using Bytes = std::span<const std::uint8_t>;

inline int signed_value(int value, int width) {
    const int sign = 1 << (width - 1);
    return (value ^ sign) - sign;
}

struct Invalid {
    int bit;
    const char* field;
};

struct Bits {
    Bytes bytes;
    int pos, end;
    const char* field = "header";

    void require(bool ok, const char* name) const {
        if (!ok) { throw Invalid{pos, name}; }
    }
    int get(int width = 1) {
        require(width >= 0 && width <= 24 && width <= end - pos, field);
        int result = 0;
        while (width) {
            const int count = std::min(width, 8 - pos % 8);
            result = (result << count) | ((bytes[pos / 8] >> (8 - pos % 8 - count)) & ((1 << count) - 1));
            pos += count;
            width -= count;
        }
        return result;
    }
    BitRange skip(int width) {
        require(width >= 0 && width <= end - pos, field);
        pos += width;
        return {pos - width, width};
    }
    void optional(int width) {
        if (get()) { skip(width); }
    }
};

struct Allocation {
    int rate = 0, slow_decay = 19, fast_decay = 83, slow_gain = 1240;
    int knee = 2304, floor = -2048, coarse = -1;
    int fast_leak = -1, slow_leak = -1;
    bool half_rate = false;
};

using Bins = std::array<int, 256>;
struct Segment {
    int offset, length, adjustment;
};
struct Channel {
    int first = 0, end = 0;
    int fine = -1, fast_gain = 640;
    Bins exponent{}, bap{};
    std::vector<Segment> delta;
    bool aht = false;
    std::array<Spectrum, 6> transform{};
};

struct Grouped {
    int remaining = 0, code = 0, divisor = 0;
    int take(Bits& bits, int base, int digits, int width);
};

struct Quantizer {
    std::array<Grouped, 6> groups{};
    double read(Bits& bits, int bap);
};

struct Coefficients {
    int a, b;
};
Coefficients gaq_coefficients(int width, int gain, bool negative);
const std::array<int, 256>& log_add();
std::array<int, 6> partitions(int code);
void read_exponents(Bits& bits, Channel& channel, int strategy);
void allocate(Bits& bits, const Allocation& params, Channel& channel, bool zero);
void read_aht(Bits& bits, Channel& channel);

struct Band {
    int lo, hi;
};
struct Bands {
    std::array<bool, 22> join{};
    std::vector<Band> ranges;
    int begin() const { return ranges.front().lo; }
    int end() const { return ranges.back().hi; }
};

struct Coordinate {
    double amplitude = 0, angle = 0, chaos = 0;
};
struct Expansion {
    int source = 0, blend = 0, attenuation = -1;
    std::vector<Band> bands;
    std::vector<double> gain;
};
struct Rotation {
    Window signal{};
    bool interpolate = false, transient = false;
    std::vector<Band> bands;
    std::vector<Coordinate> coordinates;
};

struct Plane {
    Spectrum x{};
    bool switched = false;
    std::unique_ptr<Rotation> rotation;
    std::unique_ptr<Expansion> expansion;
};

struct Random {
    std::uint64_t state = 1;
    double uniform() {
        state = 6364136223846793005ULL * state + 1442695040888963407ULL;
        return (2 * double(state >> 40) + 1 - 16777216.) / std::sqrt(281474976710655.);
    }
};
struct Noise {
    Random spx, phase;
    std::array<double, 256> fixed{};
    explicit Noise(std::uint64_t id);
};
struct Event {
    std::int64_t start, end, lag;
};
struct History {
    Noise noise;
    std::int64_t first_sample;
    explicit History(std::uint64_t id = 0, std::int64_t start = 0) : noise(id), first_sample(start) {}
    Spectrum tail{};
    Window previous{};
    std::array<double, 1024> raw{};
    std::deque<Event> events;
    void schedule(int location, int length, std::int64_t origin, std::string& warning);
    double repair(std::int64_t time, double sample);
};

struct Track {
    Speaker speaker{};
    int location = -1, length = 0;
    std::vector<Plane> blocks;
};
struct Stream {
    SyncInfo info;
    std::vector<Track> tracks;
    bool dual = false, mapped = true;
    int slot() const { return info.stream_type == 1 ? info.id + 1 : 0; }
};
struct Slice {
    int rate = 0, count = 0;
    std::vector<Stream> streams;
    std::string warning;
};
using Key = std::pair<int, Speaker>;
inline unsigned seed(unsigned program, Key key) {
    return (program * 9 + key.first) * 32 + static_cast<unsigned>(key.second);
}
using Dithers = std::map<Key, Random>;
using Histories = std::map<Key, History>;

double attenuation(int code, int index);
const Window& window();
Window synthesis(const Spectrum& spectrum, bool switched);
Stream parse(const Frame& frame, int count, const RawOptions& options, Dithers& dithers,
             decltype(&synthesis) synthesize);
void rotate(Spectrum& x, const Rotation& r, const Window& before, const Window* after, Noise& noise);
void extend(Spectrum& x, const Expansion& spx, Random& noise);
void render(Slice& slice, const Slice* next, const RawOptions& options, Histories& histories,
            std::int64_t clock, RawPcm& pcm);

}  // namespace dekophony::eac3::detail
