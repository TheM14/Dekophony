#include "decoder_internal.h"
#include "eac3_tables.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace dekophony::eac3;
using namespace dekophony::eac3::detail;
using S = Speaker;
using Result = RawDecoder::Result;
using Data = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x);                              \
    } while (0)

template <class T> std::vector<T> load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in && fs::file_size(path) % sizeof(T) == 0);
    std::vector<T> result(fs::file_size(path) / sizeof(T));
    CHECK(in.read(reinterpret_cast<char*>(result.data()), result.size() * sizeof(T)));
    return result;
}

void dump_tables(const fs::path& path) {
    std::ofstream out(path, std::ios::binary);
    auto put = [&](unsigned value) {
        for (int i = 0; i < 4; ++i) { out.put(char((value >> (8 * i)) & 255)); }
    };
    for (auto v : log_add()) { put(v); }
    for (auto& column : hearing) {
        for (int v : column) { put(v); }
    }
    for (int n = 0; n < 256; ++n) { put(unsigned(std::round(window()[n] * 1e5))); }
    for (int i = 0; i < 32; ++i) {
        for (int v : partitions(i)) { put(v); }
    }
    for (int i = 0; i < 32; ++i) {
        for (int j = 0; j < 3; ++j) { put(unsigned(std::round(attenuation(i, j) * 1e9))); }
    }
    for (int w : {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16}) {
        for (bool negative : {false, true}) {
            for (int gain : {1, 2, 4}) {
                if (gain > 1 && w > 11) { continue; }
                auto [a, b] = gaq_coefficients(w, gain, negative);
                put(a & 65535);
                put(b & 65535);
            }
        }
    }
    for (auto& row : codebook) {
        for (int v : row) { put(v & 65535); }
    }
    CHECK(out.good());
}

std::vector<RawPcm> decode(RawDecoder& decoder, Bytes data, int packet, bool trace = false) {
    std::vector<RawPcm> result;
    std::mt19937 rng(734);
    for (;;) {
        if (data.empty()) {
            decoder.finish();
        } else {
            const auto n = std::min(data.size(), packet == 0   ? data.size()
                                                 : packet == 1 ? std::size_t(1)
                                                               : std::size_t(1 + rng() % 37));
            decoder.push(data.first(n));
            data = data.subspan(n);
        }
        for (;;) {
            RawPcm pcm;
            const auto state = decoder.next(pcm);
            if (state == Result::NeedInput) { break; }
            if (state == Result::End) {
                CHECK(data.empty() && decoder.next(pcm) == Result::End);
                return result;
            }
            if (state == Result::Error) { throw std::runtime_error(decoder.status().message()); }
            for (const auto& s : pcm.streams) {
                if (trace || !s.error.empty()) {
                    std::cout << " @" << s.byte_offset << " BSI " << s.bsi_end << " " << s.error;
                    for (const auto& b : s.blocks) {
                        std::cout << " (" << b.start << "," << b.exponents;
                        for (auto& m : b.mantissas) {
                            if (m.bit) { std::cout << "," << m.bit; }
                        }
                        std::cout << "," << b.end << ")";
                    }
                    std::cout << "\n";
                }
                CHECK(s.error.empty() && s.crc_ok);
            }
            CHECK(!pcm.concealed);
            CHECK(pcm.interleaved.size() == pcm.speakers.size() * pcm.samples);
            result.push_back(std::move(pcm));
        }
    }
}

double project(const RawPcm& pcm, int channel, int block, int k) {
    double result = 0;
    for (int n = 0; n < 512; ++n) {
        const double sample = pcm.interleaved[(block * 256 + n) * pcm.speakers.size() + channel];
        result -= sample * window()[n] * std::cos(pi * (n + 128.5) * (k + .5) / 256) / 256;
    }
    return result;
}

void vector_case(const fs::path& dir, std::string name, int samples, const std::vector<S>& positions,
                 const std::string& expected = {}) {
    const auto data = load<std::uint8_t>(dir / (name + ".eac3"));
    RawOptions config;
    if (name.starts_with("ECPL-A")) { config.standard = Standard::Atsc2018; }
    if (name == "drc" || name == "group") { config.drc_scale = 1; }
    RawDecoder decoder(config);
    const auto reference = decode(decoder, data, 0);
    std::vector<double> values;
    for (const auto& frame : reference) {
        CHECK(frame.sample_rate == 48000 && frame.speakers == positions);
        CHECK(frame.pts_samples == std::int64_t(values.size() / positions.size()));
        for (auto v : frame.interleaved) { CHECK(std::isfinite(v)); }
        values.insert(values.end(), frame.interleaved.begin(), frame.interleaved.end());
    }
    CHECK(values.size() == positions.size() * samples);
    for (int packet : {1, 2}) {
        decoder.reset(123);
        const auto chunked = decode(decoder, data, packet);
        CHECK(reference.size() == chunked.size());
        for (std::size_t i = 0; i < reference.size(); ++i) {
            CHECK(chunked[i].interleaved == reference[i].interleaved);
            CHECK(chunked[i].pts_samples == reference[i].pts_samples + 123);
            CHECK(chunked[i].speakers == reference[i].speakers);
        }
    }
    const auto& pcm = reference.front();
    const auto& sync = pcm.streams.front();
    if (name == "joint" || name == "delta") {
        const bool delta = name == "delta";
        CHECK(sync.blocks[0].exponents == 183);
        CHECK(sync.blocks[0].mantissas[coupling].bit == (delta ? 1090 : 1068));
        CHECK(sync.blocks[0].mantissas[1].bit == (delta ? 1660 : 1644));
        CHECK(sync.blocks[1].end == (delta ? 4242 : 4231));
        CHECK(std::abs(project(pcm, 1, 0, 73) * 33554432 + 8192) < 1e-8);
    }
    if (name.starts_with("ECPL")) {
        const bool a = config.standard == Standard::Atsc2018;
        CHECK(sync.blocks[0].rematrix == (a ? 133 : 124));
        CHECK(sync.blocks[0].exponents == (a ? 136 : 127));
        CHECK(sync.blocks[0].mantissas[coupling].bit == (a ? 1443 : 1434));
        const double y = project(pcm, 1, 1, 66) * 33554432;
        CHECK(std::abs(y + (name == "ECPL-A-zero" ? 1024. : a ? 124.72586523 : 2048.)) < 1e-6);
    }
    if (name == "spx-minus1") {
        CHECK(sync.blocks[5].end == 7320);
        CHECK(std::abs(project(pcm, 0, 0, 25) - 1. / 64) < 1e-13);
        // Real-valued model with per-position LCG, not the optional Q15 profile.
        Random rng{std::uint64_t(3 * int(S::C) + 2)};
        const double rho = 79. / 85 - 2. / 32;
        for (int k = 73; k < 85; ++k) {
            const double x = (std::sqrt(1 - rho) + std::sqrt(3 * rho) * rng.uniform()) / 64;
            CHECK(std::abs(project(pcm, 0, 0, k) - x) < 1e-13);
        }
    }
    std::cout << name << " " << samples << "x" << positions.size();
    if (!expected.empty()) {
        const auto target = load<double>(dir / (expected + ".f64le"));
        CHECK(target.size() == values.size());
        for (std::size_t c = 0; c < positions.size(); ++c) {
            double peak = 0, sum = 0;
            for (std::size_t i = c; i < values.size(); i += positions.size()) {
                const double error = values[i] - target[i];
                peak = std::max(peak, std::abs(error));
                sum += error * error;
            }
            std::cout << " " << peak << "/" << std::sqrt(sum / samples);
            CHECK(peak < 1e-12);
        }
    }
    std::cout << "\n";
}

// Small independent bit writer for boundary tests. Never read a stored PCM
// answer when exercising the transport, error and state transitions.
struct Writer {
    Data data;
    int pos = 0;
    void put(int value, int width) {
        for (int i = width - 1; i >= 0; --i, ++pos) {
            if (pos % 8 == 0) { data.push_back(0); }
            data.back() |= std::uint8_t(((value >> i) & 1) << (7 - pos % 8));
        }
    }
};

void patch(Data& bytes, int first, int width, int value) {
    CHECK(first >= 0 && first + width <= int(bytes.size()) * 8);
    for (int i = 0; i < width; ++i) {
        const int bit = first + i, mask = 1 << (7 - bit % 8);
        auto& b = bytes[bit / 8];
        if ((value >> (width - 1 - i)) & 1) {
            b |= mask;
        } else {
            b &= ~mask;
        }
    }
}

void checksum(Data& data) {
    unsigned crc = 0;
    for (std::size_t i = 2; i < data.size() - 2; ++i) {
        crc ^= unsigned(data[i]) << 8;
        for (int j = 0; j < 8; ++j) { crc = ((crc << 1) & 65535) ^ (crc >= 32768 ? 0x8005 : 0); }
    }
    data[data.size() - 2] = std::uint8_t(crc >> 8);
    data.back() = std::uint8_t(crc);
}

// Six long mono blocks, zero-bit allocation, optional dither, explicit
// addbsi, skip and aux fields. No byte alignment at the skip boundary.
Data mono(int rate, int code, bool dither, int skip = 0) {
    Writer w;
    w.put(0x0b77, 16);
    w.put(0, 16);
    w.put(rate, 2);
    w.put(code, 2);
    w.put(2, 4);
    w.put(16, 5);
    w.put(27, 5);
    w.put(0, 3);
    w.put(1, 1);
    w.put(1, 6);
    w.put(0x010f, 16);
    w.put(1, 1);  // expstre
    w.put(0, 5);  // ahte, SNR mode, events, switches
    w.put(1, 1);  // dithflage
    w.put(0, 3);
    w.put(1, 1);  // skipflde
    w.put(0, 1);
    w.put(1, 2);   // D15
    w.put(0, 10);  // reuse
    w.put(0, 16);  // convexpstr, SNR, no block start codes
    for (int b = 0; b < 6; ++b) {
        w.put(dither, 1);
        w.put(0, 2);  // dynrnge, SPX
        if (!b) {
            w.put(0, 6);
            w.put(10, 4);
            for (int i = 0; i < 24; ++i) { w.put(62, 7); }
            w.put(0, 2);
        }
        w.put(0, 1);  // convsnroffste
        w.put(!b, 1);
        if (!b) {
            w.put(skip, 9);
            for (int i = 0; i < skip; ++i) { w.put(i & 255, 8); }
        }
    }
    while (w.pos % 16 != 8) { w.put(0, 1); }
    w.put(0x5a, 8);
    w.put(8, 14);
    w.put(2, 2);
    w.put(0, 16);
    patch(w.data, 21, 11, int(w.data.size()) / 2 - 1);
    checksum(w.data);
    return w.data;
}

// Six long blocks of 5.1 at 48 kHz. A flat exponent of 4 and coarse offset 6
// allocate 28 three-level mantissas in L. All other channels have zero BAP.
void write_fixture(const fs::path& path) {
    Writer w;
    w.put(0x0b77, 16);
    w.put(0, 16);     // independent 0, patch frame length below
    w.put(0x3f, 8);   // 48 kHz, six blocks, 3/2 + LFE
    w.put(16, 5);
    w.put(31, 5);
    w.put(0, 4);      // no compression, mixing, info or additional BSI
    w.put(0, 6);
    w.put(1, 1);      // explicit dither flags
    w.put(0, 5);
    w.put(0, 6);      // no coupling
    w.put(0, 25);     // D15, then reuse on all five full-band channels
    w.put(32, 6);     // LFE exponents in block 0
    w.put(0, 25);     // converter exponent strategies
    w.put(6, 6);
    w.put(0, 5);      // fine offset, block starts
    for (int b = 0; b < 6; ++b) {
        w.put(0, 7);  // no dither, dynamic range word or SPX
        if (!b) {
            w.put(0, 30); // bandwidth code 0 on all five channels
            for (int c = 0; c < 6; ++c) {
                w.put(c == 0 ? 4 : 15, 4);
                for (int k = 0; k < (c == 5 ? 2 : 24); ++k) { w.put(62, 7); }
                if (c != 5) { w.put(0, 2); }
            }
        }
        w.put(0, 1); // no converter SNR offset
        // Only bin 4 is active. Alternate signs between successive blocks.
        for (int g = 0; g < 10; ++g) { w.put(g == 1 ? (b % 2 ? 10 : 16) : 13, 5); }
    }
    w.put(0, 18); // auxdatae, crcrsv, CRC
    while (w.pos % 16) { w.put(0, 1); }
    patch(w.data, 21, 11, int(w.data.size()) / 2 - 1);
    checksum(w.data);
    RawDecoder decoder;
    auto frames = decode(decoder, w.data, 0);
    CHECK(frames.size() == 1 && frames[0].speakers.size() == 6);
    for (const auto& b : frames[0].streams[0].blocks) { CHECK(b.mantissas[0].length == 50); }
    std::ofstream file(path, std::ios::binary);
    for (int i = 0; i < 4; ++i) { file.write(reinterpret_cast<const char*>(w.data.data()), w.data.size()); }
    file.close();
    CHECK(file);
}

Data concat(Data a, const Data& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

void transport() {
    RawDecoder decoder;
    RawPcm pcm;
    const auto good = mono(0, 3, true);
    const auto quiet = mono(0, 3, false, 511);
    for (auto bytes : {good, quiet}) {
        for (std::size_t n = 1; n < bytes.size(); ++n) {
            decoder.reset();
            decoder.push(Bytes(bytes).first(n));
            CHECK(decoder.next(pcm) == Result::NeedInput);
            decoder.finish();
            CHECK(decoder.next(pcm) == Result::Error);
            CHECK(decoder.status().code() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
        }
    }
    decoder.reset();
    const auto frames = decode(decoder, concat(concat(good, good), quiet), 2);
    CHECK(frames.size() == 3 && frames[0].interleaved != frames[1].interleaved);
    CHECK(frames[0].streams[0].blocks[0].skip.length == 0);
    CHECK(frames[2].streams[0].blocks[0].skip.length == 511 * 8);
    CHECK(frames[2].streams[0].aux.length == 8 && frames[2].streams[0].addbsi.length == 16);
    CHECK(std::abs(frames[0].streams[0].blocks[0].gain[0] - std::pow(10., -.2)) < 1e-14);
    CHECK(std::any_of(frames[2].interleaved.begin(), frames[2].interleaved.begin() + 256,
                      [](double x) { return x != 0; }));
    decoder.reset();
    CHECK(decode(decoder, good, 1)[0].interleaved == frames[0].interleaved);
    decoder.reset();
    decoder.push(Bytes(good).first(23));
    CHECK(decoder.next(pcm) == Result::NeedInput);
    decoder.reset();
    const auto clean = decode(decoder, quiet, 1);
    for (double v : clean.front().interleaved) { CHECK(v == 0); }

    for (int i = 0; i < 3; ++i) {
        const int rates[] = {48000, 44100, 32000};
        decoder.reset();
        CHECK(decode(decoder, mono(i, 3, false), 2).front().sample_rate == rates[i]);
        const auto half = mono(3, i, false);
        RawDecoder atsc({Standard::Atsc2018});
        CHECK(decode(atsc, half, 1).front().sample_rate == rates[i] / 2);
        decoder.reset();
        decoder.push(half);
        decoder.finish();
        CHECK(decoder.next(pcm) == Result::Error);
    }

    for (int bsid : {9, 10, 17}) {
        auto invalid = good;
        patch(invalid, 40, 5, bsid);
        checksum(invalid);
        decoder.reset();
        decoder.push(invalid);
        decoder.finish();
        CHECK(decoder.next(pcm) == Result::Frame && pcm.concealed && pcm.samples == 1536);
        for (double v : pcm.interleaved) { CHECK(v == 0); }
    }
    auto bad = good;
    patch(bad, int(bad.size()) * 8 - 32, 14, 16383);
    checksum(bad);
    decoder.reset();
    decoder.push(bad);
    decoder.finish();
    CHECK(decoder.next(pcm) == Result::Frame && pcm.concealed && pcm.streams[0].crc_ok);
    CHECK(pcm.streams[0].error.find("auxdatal") != std::string::npos);
    bad = good;
    bad[20] ^= 4;
    decoder.reset();
    const auto recovered = decode(decoder, concat(concat({0, 1, 2}, bad), good), 1);
    CHECK(recovered.size() == 1 && !recovered[0].warning.empty());
    CHECK(recovered[0].interleaved == frames[0].interleaved);
    patch(bad, 21, 11, 2047);
    decoder.reset();
    const auto resync = decode(decoder, concat(bad, good), 2);
    CHECK(resync.size() == 1 && resync[0].interleaved == frames[0].interleaved);
}

void numerics() {
    Random rng{1};
    for (int z : {7100271, 8546438, 10877665, 6423381, 13345398}) {
        rng.uniform();
        CHECK(int(rng.state >> 40) == z);
    }
    for (int base : {3, 5, 7, 11, 15}) {
        const int digits = base < 7 ? 3 : base == 11 ? 2 : 1;
        const int count = int(std::pow(base, digits));
        const int width = int(std::ceil(std::log2(count)));
        for (int word = 0; word < (1 << width); ++word) {
            const Data bytes{std::uint8_t(word << (8 - width))};
            Bits bits{bytes, 0, width};
            Grouped group;
            try {
                int value = 0;
                for (int d = 0; d < digits; ++d) {
                    value = base * value + group.take(bits, base, digits, width);
                }
                CHECK(word < count && value == word && bits.pos == width);
            } catch (const Invalid&) { CHECK(word >= count); }
        }
    }
    Writer writer;
    writer.put(21, 5);
    writer.put(62, 7);
    writer.put(60, 7);
    Bits bits{writer.data, 0, writer.pos};
    Quantizer q;
    CHECK(q.read(bits, 1) == 2. / 3 && bits.pos == 5);
    CHECK(q.read(bits, 2) == 0 && bits.pos == 12);
    CHECK(q.read(bits, 1) == 0 && bits.pos == 12);
    CHECK(q.read(bits, 4) == 0 && bits.pos == 19);
    CHECK(q.read(bits, 1) == -2. / 3 && bits.pos == 19);

    Allocation ba;
    ba.coarse = 41;
    ba.fast_leak = ba.slow_leak = 768;
    Channel c;
    c.exponent.fill(10);
    c.first = 37;
    c.end = 73;
    c.fine = 0;
    c.delta.push_back({0, 1, 512});
    allocate(bits, ba, c, false);
    for (int i = 37; i < 73; ++i) { CHECK(c.bap[i] == (i < 40 ? 14 : 15)); }
    c.first = 0;
    c.end = 7;
    c.delta.clear();
    for (const auto& [coarse, fine, p] : {std::array{15, 0, 6}, {7, 8, 1}, {11, 8, 3}}) {
        ba.coarse = coarse;
        c.fine = fine;
        allocate(bits, ba, c, false);
        for (int i = 0; i < 7; ++i) { CHECK(c.bap[i] == p); }
    }
    // ATSC 7.16 and E3.1 in address order. With a constant exponent
    // of 10 the seven LFE masks are 1280, so SNR can sweep every address.
    constexpr int expected[2][64] = {
        {0,1,1,1,1,1,2,2, 3,3,3,4,4,5,5,6, 6,6,6,7,7,7,7,8, 8,8,8,9,9,9,9,10,
         10,10,10,11,11,11,11,12, 12,12,12,13,13,13,13,14, 14,14,14,14,14,14,14,15, 15,15,15,15,15,15,15,15},
        {0,1,2,3,4,5,6,7, 8,8,8,8,9,9,9,10, 10,10,10,11,11,11,11,12, 12,12,12,13,13,13,13,14,
         14,14,14,15,15,15,15,16, 16,16,16,17,17,17,17,18, 18,18,18,18,18,18,18,19, 19,19,19,19,19,19,19,19}
    };
    for (bool aht : {false, true}) {
        c.aht = aht;
        for (int i = 0; i < 64; ++i) {
            ba.coarse = 7 + i / 2;
            c.fine = 8 * (i % 2);
            allocate(bits, ba, c, false);
            for (int k = 0; k < 7; ++k) { CHECK(c.bap[k] == expected[aht][i]); }
        }
    }
    for (const auto& [location, length] : {std::pair{325, 64}, {709, 64}, {447, 0}, {320, 255}, {1023, 0}}) {
        History state;
        std::string warning;
        state.schedule(location, length, 0, warning);
        CHECK(warning.empty());
        const int t = 4 * location, pre = 256 + t % 256;
        const int first = t - pre - length - 256;
        const int source = t - 512 - 2 * pre;
        for (int n = 0; n < t + 256; ++n) {
            const double y = state.repair(n, n / 8192.);
            if (n < first || n >= t) {
                CHECK(y == n / 8192.);
            } else if (n >= first + 256 && n < t - 128) {
                CHECK(y == (source + n - first) / 8192.);
            }
        }
    }
}

// Converted independent stream, dual mono, different per-program DRC.
// Zero bit allocation plus enabled dither makes both outputs observable.
Data converted() {
    Writer w;
    w.put(0x0b77, 16);
    w.put(2, 2);
    w.put(0, 14);
    w.put(0x30, 8);
    w.put(16, 5);
    for (int d : {31, 27}) {
        w.put(d, 5);
        w.put(0, 1);
    }
    w.put(0, 2);   // mixing and info
    w.put(20, 6);  // original AC-3 frame size code
    w.put(0, 1);   // addbsie
    w.put(0, 12);  // audfrm through spxattene
    w.put(0, 10);  // two frame partition codes (D15 followed by reuse)
    w.put(0, 11);  // shared SNR and no block offsets
    for (int b = 0; b < 6; ++b) {
        if (!b) {
            w.put(0x120, 9);
            w.put(0x1e0, 9);
        } else {
            w.put(0, 2);
        }
        w.put(0, 1);
        if (!b) {
            w.put(0, 12);
            for (int i = 0; i < 2; ++i) {
                w.put(10, 4);
                for (int k = 0; k < 24; ++k) { w.put(62, 7); }
                w.put(0, 2);
            }
        }
    }
    w.put(0, 18);
    while (w.pos % 16) { w.put(0, 1); }
    patch(w.data, 21, 11, int(w.data.size()) / 2 - 1);
    checksum(w.data);
    return w.data;
}

void extra_tools() {
    const auto dual = converted();
    RawOptions opts;
    opts.drc_scale = 1;
    RawDecoder decoder(opts);
    const auto pair = decode(decoder, dual, 1);
    CHECK(pair.size() == 1 && pair.front().speakers == std::vector<S>({S::Ch1, S::Ch2}));
    for (const auto& b : pair[0].streams[0].blocks) {
        CHECK(b.gain[0] == 2 && b.gain[1] == .5 * std::pow(10., -.2));
    }
    RawDecoder unscaled;
    const auto plain = decode(unscaled, dual, 2);
    for (int i = 0; i < 3072; ++i) {
        CHECK(pair[0].interleaved[i] == plain[0].interleaved[i] * (i % 2 == 0 ? 2. : .5));
    }

    // All 956 VQ rows, including the transition from 5 to 7 index bits.
    Channel c;
    c.end = 1;
    int row = 0;
    for (int p = 1; p <= 7; ++p) {
        const int width = p < 5 ? p + 1 : p + 2;
        c.bap[0] = p;
        for (int index = 0; index < (1 << width); ++index, ++row) {
            Writer writer;
            writer.put(0, 2);
            writer.put(index, width);
            Bits bits{writer.data, 0, writer.pos};
            read_aht(bits, c);
            CHECK(bits.pos == 2 + width);
            for (int j = 0; j < 6; ++j) {
                double restored = 0;
                for (int b = 0; b < 6; ++b) {
                    const double weight = j ? std::sqrt(2.) * std::cos(pi * j * (2 * b + 1) / 12) : 1.;
                    restored += c.transform[b][0] * weight / 6;
                }
                CHECK(std::abs(restored - codebook[row][j] / 32768.) < 1e-14);
            }
        }
    }
    CHECK(row == 956);

    for (int mode : {1, 2}) {
        c.bap[0] = 8;
        Writer writer;
        writer.put(mode, 2);
        writer.put(1, 1);
        writer.put(1 << (2 - mode), 3 - mode);  // escape
        writer.put(0, 1 + mode);
        for (int j = 1; j < 6; ++j) { writer.put(0, 3 - mode); }
        Bits bits{writer.data, 0, writer.pos};
        read_aht(bits, c);
        CHECK(bits.pos == writer.pos);
        for (const auto& block : c.transform) { CHECK(block[0] == 1. / (1 << mode)); }
    }

    // The second band does not fit in the remaining 12 source bins.
    // Copy from 25 again, measure RMS before attenuating the seam.
    Expansion spx{25, 0, 4, {{49, 61}, {61, 85}}, {1, 1}};
    Spectrum x{};
    for (int i = 1; i <= 24; ++i) { x[24 + i] = i / 256.; }
    Random random{2}, reference{2};
    extend(x, spx, random);
    for (int i = 0; i < 12; ++i) { reference.uniform(); }
    const double rho = 73. / 85;
    const double rms = std::sqrt(25 * 49. / 6) / 256;
    const double first = std::sqrt(1 - rho) / 512 + std::sqrt(3 * rho) * rms * reference.uniform();
    CHECK(std::abs(x[61] - first) < 1e-14);
    CHECK(x[48] == 24. / 256 * attenuation(4, 1));
    spx.source = 37;
    spx.attenuation = -1;
    spx.blend = 31;
    x.fill(0);
    x[37] = .5;
    extend(x, spx, random);
    CHECK(x[49] == .5 && x[61] == .5 && x[73] == .5);
}

void unit_tests() {
    extra_tools();
    transport();
    numerics();
    double peak = 0;
    for (int k = 0; k < 256; ++k) {
        Spectrum basis{};
        basis[k] = 1;
        for (bool switched : {false, true}) {
            const auto signal = synthesis(basis, switched);
            for (int n = 0; n < 512; ++n) {
                const double expected =
                    switched ? (n / 256 != k % 2
                                    ? 0.
                                    : -std::cos(pi * (n % 256 + .5 + 128 * (k % 2)) * (k / 2 + .5) / 128))
                             : -std::cos(pi * (n + 128.5) * (k + .5) / 256);
                peak = std::max(peak, std::abs(signal[n] - window()[n] * expected));
            }
        }
    }
    std::cout << "IMDCT maximum error " << peak << "\n";
    CHECK(peak < 5e-13);
}

void recovery(const fs::path& dir) {
    const auto good = load<std::uint8_t>(dir / "joint.eac3");
    auto bad = good;
    bad[340] ^= 1;
    RawDecoder decoder;
    RawPcm pcm;
    decoder.push(concat(bad, good));
    decoder.finish();
    CHECK(decoder.next(pcm) == Result::Frame && pcm.concealed);
    CHECK(!pcm.streams[0].crc_ok && pcm.samples == 512 && pcm.pts_samples == 0);
    for (double v : pcm.interleaved) { CHECK(v == 0); }
    CHECK(decoder.next(pcm) == Result::Frame && !pcm.concealed && pcm.pts_samples == 512);
    CHECK(decoder.next(pcm) == Result::End);
    decoder.reset();
    CHECK(decode(decoder, good, 1).front().interleaved == pcm.interleaved);

    auto invalid = load<std::uint8_t>(dir / "long.eac3");
    patch(invalid, 93, 7, 127);
    checksum(invalid);
    decoder.reset();
    decoder.push(invalid);
    decoder.finish();
    CHECK(decoder.next(pcm) == Result::Frame && pcm.concealed && pcm.streams[0].crc_ok);
    CHECK(pcm.streams[0].error.find("grouped digit") != std::string::npos);

    const auto expanded = load<std::uint8_t>(dir / "expanded.eac3");
    auto core = load<std::uint8_t>(dir / "core.eac3");
    const Data dep(expanded.begin() + core.size(), expanded.end());
    auto lost = dep;
    lost[200] ^= 8;
    decoder.reset();
    decoder.push(concat(concat(core, lost), expanded));
    decoder.finish();
    CHECK(decoder.next(pcm) == Result::Frame && pcm.concealed && pcm.speakers.size() == 8);
    CHECK(pcm.streams[0].crc_ok && !pcm.streams[1].crc_ok);
    for (int i = 0; i < 512; ++i) {
        for (int j = 4; j < 8; ++j) { CHECK(pcm.interleaved[8 * i + j] == 0); }
    }
    CHECK(decoder.next(pcm) == Result::Frame && !pcm.concealed && pcm.pts_samples == 512);

    for (int map : {0x1810, 0x1804}) {
        auto height = dep;
        patch(height, 60, 16, map);
        checksum(height);
        decoder.reset();
        const auto result = decode(decoder, concat(core, height), 1);
        CHECK(result[0].speakers[4] == S::Ls && result[0].speakers[5] == S::Rs);
        CHECK(result[0].speakers[6] == (map == 0x1810 ? S::Vhl : S::Lts));
        CHECK(result[0].speakers[7] == (map == 0x1810 ? S::Vhr : S::Rts));
    }
    patch(core, 18, 3, 1);
    checksum(core);
    const auto both = concat(expanded, concat(core, dep));
    const auto twice = concat(both, both);
    FrameReader reader(twice.data(), twice.size());
    for (int i = 0; i < 8; ++i) {
        Frame f;
        CHECK(reader.next(&f) == FrameReader::Next::Ok && f.audio_frame_index == unsigned(i / 4));
    }
    RawOptions config;
    config.program = 1;
    RawDecoder second(config);
    const auto program = decode(second, twice, 1);
    CHECK(program.size() == 2 && program[1].pts_samples == 512);
    CHECK(program[0].streams.size() == 2 && program[0].streams[0].id == 1);
    CHECK(program[0].streams[1].id == 0 && program[0].speakers.size() == 8);
    decoder.reset();
    CHECK(decode(decoder, twice, 2).front().interleaved == program.front().interleaved);

    const auto drc = load<std::uint8_t>(dir / "drc.eac3");
    config = {};
    config.core_only = true;
    config.drc_scale = 1;
    config.heavy_compression = true;
    RawDecoder base(config);
    const auto down = decode(base, drc, 2);
    CHECK(down[0].speakers.size() == 6 && down[0].streams[0].blocks[0].gain[0] == .5);
    config.core_only = false;
    RawDecoder heavy(config);
    const auto full = decode(heavy, drc, 2);
    CHECK(full[0].streams[1].compr[0] == 0 && full[0].streams[0].blocks[0].gain[0] == 1);
    CHECK(full[0].interleaved == program.front().interleaved);

    auto amplitude = load<std::uint8_t>(dir / "ECPL-E.eac3");
    for (int q = 0; q < 32; ++q) {
        patch(amplitude, 113, 5, q);
        checksum(amplitude);
        decoder.reset();
        const auto test = decode(decoder, amplitude, 0);
        // Direct exponent/mantissa interpretation of ATSC E3.10.
        const int mantissa[] = {16, 27, 23, 19};
        const double value = q == 0 ? 1. : q == 31 ? 0. : std::ldexp(mantissa[q % 4] / 32., -(q - 1) / 4);
        CHECK(std::abs(project(test[0], 0, 0, 63) * 4096 - value) < 1e-12);
    }
    const auto ecpl = load<std::uint8_t>(dir / "ECPL-A.eac3");
    RawDecoder atsc({Standard::Atsc2018});
    const auto one = decode(atsc, ecpl, 0);
    atsc.reset();
    const auto contiguous = decode(atsc, concat(ecpl, ecpl), 1);
    CHECK(contiguous.size() == 2 && contiguous[0].interleaved != one[0].interleaved);
    atsc.reset();
    const auto gap = decode(atsc, concat(concat(ecpl, {0x55, 0xaa}), ecpl), 2);
    CHECK(gap.size() == 2 && !gap[1].warning.empty());
    for (const auto& frame : gap) { CHECK(frame.interleaved == one[0].interleaved); }
    atsc.reset();
    const auto change = decode(atsc, concat(ecpl, mono(1, 3, true)), 2);
    CHECK(change[0].interleaved == one[0].interleaved && change[1].sample_rate == 44100);
}

void vectors(const fs::path& dir) {
    recovery(dir);
    const std::vector<S> core{S::L, S::R, S::C, S::LFE, S::Ls, S::Rs};
    const std::vector<S> expanded{S::L, S::R, S::C, S::LFE, S::Lrs, S::Rrs, S::Ls, S::Rs};
    for (auto name : {"silence", "long", "short", "tail"}) { vector_case(dir, name, 256, {S::C}); }
    vector_case(dir, "pair", 512, {S::C});
    vector_case(dir, "triple", 768, {S::C});
    for (auto name : {"frame", "AHT", "spx-minus1"}) { vector_case(dir, name, 1536, {S::C}); }
    vector_case(dir, "sequence", 5376, {S::C}, "expected-mono");
    for (auto name : {"joint", "delta"}) { vector_case(dir, name, 512, {S::L, S::R, S::LFE}, name); }
    for (auto name : {"group", "VQ", "GAQ"}) { vector_case(dir, name, 1536, {S::C, S::LFE}, name); }
    vector_case(dir, "core", 512, core, "core");
    for (auto name : {"expanded", "drc"}) { vector_case(dir, name, 512, expanded, name); }
    for (auto name : {"ECPL-E", "ECPL-A"}) { vector_case(dir, name, 768, {S::L, S::R}, name); }
    vector_case(dir, "ECPL-A-zero", 768, {S::L, S::R});
    vector_case(dir, "remat-minus1", 1536, {S::L, S::R}, "remat-minus1");
}

int main(int argc, char** argv) try {
    if (argc == 3 && std::string(argv[1]) == "--tables") {
        dump_tables(argv[2]);
    } else if (argc == 3 && std::string(argv[1]) == "--fixture") {
        write_fixture(argv[2]);
    } else if (argc == 3 && std::string(argv[1]) == "--decode") {
        RawDecoder d;
        const auto frames = decode(d, load<std::uint8_t>(argv[2]), 0, true);
        std::cout << frames.size() << " frames\n";
    } else if (argc == 2) {
        vectors(argv[1]);
    } else {
        unit_tests();
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << "\n" << error.what() << "\n";
    return 1;
}
