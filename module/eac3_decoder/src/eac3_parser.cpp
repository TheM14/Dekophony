#include "decoder_internal.h"
#include "eac3_syncframe.h"

#include <bit>

namespace dekophony::eac3::detail {
namespace {

using S = Speaker;
const std::vector<S> layouts[] = {{S::Ch1, S::Ch2},
                                  {S::C},
                                  {S::L, S::R},
                                  {S::L, S::C, S::R},
                                  {S::L, S::R, S::Cs},
                                  {S::L, S::C, S::R, S::Cs},
                                  {S::L, S::R, S::Ls, S::Rs},
                                  {S::L, S::C, S::R, S::Ls, S::Rs}};

std::vector<S> positions(const Frame& f) {
    if (!f.has_chanmap) {
        auto result = layouts[f.acmod];
        if (f.lfeon) { result.push_back(S::LFE); }
        return result;
    }
    static const std::vector<S> entries[] = {{S::L},   {S::C},           {S::R},           {S::Ls},
                                             {S::Rs},  {S::Lc, S::Rc},   {S::Lrs, S::Rrs}, {S::Cs},
                                             {S::Ts},  {S::Lsd, S::Rsd}, {S::Lw, S::Rw},   {S::Vhl, S::Vhr},
                                             {S::Vhc}, {S::Lts, S::Rts}, {S::LFE2},        {S::LFE}};
    std::vector<S> result;
    for (int i = 0; i < 16; ++i) {
        if (f.chanmap & (0x8000 >> i)) { result.insert(result.end(), entries[i].begin(), entries[i].end()); }
    }
    return result;
}

struct Plan {
    bool strategy = false, coupled = false;
    std::array<int, 7> exponent{};
};

struct Tool {
    Bands bands;
    bool active[5]{}, initialized[5]{};
    int code = 0;
    explicit Tool(std::initializer_list<int> defaults) {
        for (int i : defaults) { bands.join[i] = true; }
    }
    int size() const { return static_cast<int>(bands.ranges.size()); }
    void split(Bits& bits, int first, int end, int limit, int min_join, int (*edge)(int), bool ac3 = false) {
        bits.require(first >= 0 && first < end && end <= limit, "subband range");
        if (ac3 || bits.get()) {
            for (int i = std::max(min_join, first + 1); i < end; ++i) { bands.join[i] = bits.get() != 0; }
        }
        bands.ranges.clear();
        for (int i = first; i < end; ++i) {
            if (i == first || !bands.join[i]) {
                bands.ranges.push_back({edge(i), edge(i + 1)});
            } else {
                bands.ranges.back().hi = edge(i + 1);
            }
        }
    }
};

double coordinate(Bits& bits, int width, int master) {
    const int exponent = bits.get(4);
    const int mantissa = bits.get(width);
    const bool hidden = exponent < 15;
    return std::ldexp(double(mantissa + (hidden << width)), -exponent - 3 * master - width - hidden);
}

int spx_edge(int i) {
    return 25 + 12 * i;
}
int cpl_edge(int i) {
    return 37 + 12 * i;
}
int ecpl_edge(int i) {
    return i < 4 ? 13 + 6 * i : cpl_edge(i - 4);
}

class Parser {
    const Frame& f;
    const int blocks, mode, channels, programs;
    const bool ac3, atsc;
    Stream& out;
    SyncInfo& info;
    decltype(&synthesis) synthesize;
    Bits bits;
    int block = -1;

    Plan plans[6]{};
    bool switches = true, dithering = true, explicit_ba = true;
    bool fast_gain = false, delta = true, skip = true;
    int snr_mode = 2;
    int attenuation_code[5] = {-1, -1, -1, -1, -1};
    int dynamic[2]{};
    bool dither[5]{};
    Tool spx{8, 10, 12, 14, 16};
    Tool cpl{8, 10, 11, 13, 14, 15, 16, 17};
    Tool ecpl{9, 11, 13, 15, 16, 17, 19, 20, 21};
    bool extension = false, enhanced = false, phase = false, interpolate = false;
    int start_band = 0, source = 0, blend[5]{};
    std::vector<double> spx_gain[5];
    std::vector<Coordinate> coords[5];
    bool transient[5]{}, flip[22]{}, remat[4]{};
    int remat_count = 0;
    Allocation params;
    Channel coded[7];
    std::array<Random, 5> noise{};
    std::vector<int> order;

    void bsi();
    void mixing();
    void control();
    void extension_data();
    void coupling_data();
    void stereo();
    void exponents();
    void allocation();
    void mantissas();
    void audio_block();
    Plane& plane(int i) { return out.tracks[i].blocks[block]; }
    Tool& current() { return enhanced ? ecpl : cpl; }

public:
    Parser(const Frame& frame, int count, const RawOptions& options, Stream& stream,
           decltype(&synthesis) transform)
        : f(frame), blocks(count), mode(f.acmod), channels(int(layouts[mode].size())), programs(mode ? 1 : 2),
          ac3(!f.codec), atsc(options.standard == Standard::Atsc2018), out(stream), info(out.info),
          synthesize(transform),
          bits{{f.data, f.size}, 45, int(f.size) * 8} {}
    void decode(Dithers& dithers, unsigned program);
};

void Parser::mixing() {
    if (mode > 2) { bits.skip(2); }
    if (mode > 2 && mode % 2) { bits.skip(6); }
    if (mode & 4) { bits.skip(6); }
    if (f.lfeon) { bits.optional(5); }
    if (f.strmtyp != 0) { return; }
    for (int p = 0; p <= programs; ++p) { bits.optional(6); }
    switch (bits.get(2)) {
    case 1: bits.skip(5); break;
    case 2: bits.skip(12); break;
    case 3: {
        const int length = (bits.get(5) + 2) * 8;
        const auto area = bits.skip(length);
        Bits mix{bits.bytes, area.bit, bits.pos, "mixdeflen"};
        if (mix.get()) {
            mix.skip(5);
            for (int i = 0; i < 7; ++i) { mix.optional(4); }
            if (mix.get()) {
                mix.optional(4);
                mix.optional(4);
            }
        }
        if (mix.get()) {
            mix.skip(5);
            if (mix.get()) {
                mix.skip(7);
                mix.optional(8);
            }
        }
        break;
    }
    }
    if (mode < 2) {
        for (int p = 0; p < programs; ++p) { bits.optional(14); }
    }
    if (bits.get()) {
        for (int b = 0; b < blocks; ++b) {
            if (blocks == 1 || bits.get()) { bits.skip(5); }
        }
    }
}

void Parser::bsi() {
    bits.field = "BSI";
    if (ac3) {
        bits.skip(6);
        if (mode > 1 && mode % 2) { bits.skip(2); }
        if (mode & 4) { bits.skip(2); }
        if (mode == 2) { bits.skip(2); }
        bits.skip(1);
    }
    for (int p = 0; p < programs; ++p) {
        info.dialnorm[p] = bits.get(5);
        if (bits.get()) { info.compr[p] = bits.get(8); }
        if (ac3) {
            bits.optional(8);
            bits.optional(7);
        }
    }
    if (ac3) {
        bits.skip(2);
        bits.optional(14);
        bits.optional(14);
    } else {
        if (f.strmtyp == 1) { bits.optional(16); }
        if (bits.get()) { mixing(); }
        if (bits.get()) {
            bits.skip(5);
            if (mode == 2) { bits.skip(4); }
            if (mode >= 6) { bits.skip(2); }
            for (int p = 0; p < programs; ++p) { bits.optional(8); }
            if (!params.half_rate) { bits.skip(1); }
        }
        if (!f.strmtyp && blocks != 6) { bits.skip(1); }
        if (f.strmtyp == 2 && (blocks == 6 || bits.get())) { bits.require(bits.get(6) <= 37, "frmsizecod"); }
    }
    if (bits.get()) { info.addbsi = bits.skip(8 * (bits.get(6) + 1)); }
    info.bsi_end = bits.pos;
}

void Parser::control() {
    bits.field = "audfrm";
    const bool individual = blocks != 6 || bits.get();
    const bool hybrid = blocks == 6 && bits.get();
    snr_mode = bits.get(2);
    bits.require(snr_mode < 3, "snroffststr");
    const bool events = bits.get() != 0;
    switches = bits.get() != 0;
    dithering = bits.get() != 0;
    explicit_ba = bits.get() != 0;
    fast_gain = bits.get() != 0;
    delta = bits.get() != 0;
    skip = bits.get() != 0;
    const bool attenuate = bits.get() != 0;

    int coupled = 0;
    for (int b = 0; b < blocks && mode > 1; ++b) {
        auto& plan = plans[b];
        plan.strategy = b == 0 || bits.get();
        plan.coupled = plan.strategy ? bits.get() != 0 : plans[b - 1].coupled;
        coupled += plan.coupled;
    }
    if (individual) {
        for (int b = 0; b < blocks; ++b) {
            auto& plan = plans[b];
            if (plan.coupled) { plan.exponent[coupling] = bits.get(2); }
            for (int c = 0; c < channels; ++c) { plan.exponent[c] = bits.get(2); }
        }
    } else {
        for (int i = coupled ? -1 : 0; i < channels; ++i) {
            const auto sequence = partitions(bits.get(5));
            for (int b = 0; b < 6; ++b) { plans[b].exponent[i < 0 ? coupling : i] = sequence[b]; }
        }
    }
    if (f.lfeon) {
        for (int b = 0; b < blocks; ++b) { plans[b].exponent[lfe] = bits.get(); }
    }
    if (!f.strmtyp && (blocks == 6 || bits.get())) { bits.skip(5 * channels); }
    if (hybrid) {
        auto eligible = [&](int c) {
            int updates = 0;
            for (const auto& plan : plans) {
                updates += plan.exponent[c] || (c == coupling && plan.strategy);
            }
            if (updates == 1) { coded[c].aht = bits.get() != 0; }
        };
        if (coupled == 6) { eligible(coupling); }
        for (int c = 0; c < channels; ++c) { eligible(c); }
        if (f.lfeon) { eligible(lfe); }
    }
    if (!snr_mode) {
        params.coarse = bits.get(6);
        const int fine = bits.get(4);
        for (auto& c : coded) { c.fine = fine; }
    }
    if (events) {
        for (int c = 0; c < channels; ++c) {
            if (bits.get()) {
                out.tracks[c].location = bits.get(10);
                out.tracks[c].length = bits.get(8);
            }
        }
    }
    if (attenuate) {
        for (int c = 0; c < channels; ++c) {
            if (bits.get()) { attenuation_code[c] = bits.get(5); }
        }
    }
    if (blocks > 1 && bits.get()) {
        bits.skip((blocks - 1) * (4 + int(std::bit_width(unsigned(f.size / 2 - 1)))));
    }
}

void Parser::extension_data() {
    bits.field = "SPX";
    if (!block || bits.get()) {
        extension = bits.get() != 0;
        for (int i = 0; i < channels; ++i) { spx.active[i] = extension && (mode == 1 || bits.get()); }
        if (extension) {
            source = spx_edge(bits.get(2));
            const int u = spx.code = bits.get(3);
            const int v = bits.get(3);
            start_band = u < 6 ? u + 2 : 2 * u - 3;
            const int last = v < 3 ? v + 5 : 2 * v + 3;
            spx.split(bits, start_band, last, 17, 0, spx_edge);
            bits.require(source < spx.bands.begin(), "SPX source");
        }
    }
    for (int i = 0; i < channels; ++i) {
        if (!spx.active[i]) {
            spx.initialized[i] = false;
            continue;
        }
        if (!spx.initialized[i] || bits.get()) {
            blend[i] = bits.get(5);
            const int master = bits.get(2);
            spx_gain[i].resize(spx.size());
            for (auto& gain : spx_gain[i]) { gain = 32 * coordinate(bits, 2, master); }
            spx.initialized[i] = true;
        }
        bits.require(int(spx_gain[i].size()) == spx.size(), "SPX coordinate reuse");
        if (synthesize) {
            plane(i).expansion = std::make_unique<Expansion>(
                Expansion{source, blend[i], attenuation_code[i], spx.bands.ranges, spx_gain[i]});
        }
    }
}

void Parser::coupling_data() {
    bits.field = "coupling";
    auto& plan = plans[block];
    if (ac3) {
        plan.strategy = bits.get() != 0;
        bits.require(block || plan.strategy, "initial cplstre");
        plan.coupled = plan.strategy ? bits.get() != 0 : plans[block - 1].coupled;
    }
    if (!plan.coupled) {
        enhanced = phase = false;
        params.fast_leak = -1;
        coded[coupling].end = 0;
        coded[coupling].delta.clear();
        for (int i = 0; i < channels; ++i) {
            cpl.active[i] = cpl.initialized[i] = ecpl.initialized[i] = false;
        }
        return;
    }
    if (plan.strategy) {
        const bool previous = enhanced;
        enhanced = !ac3 && bits.get();
        auto& tool = current();
        int members = 0;
        for (int i = 0; i < channels; ++i) {
            if (previous != enhanced) { tool.initialized[i] = false; }
            tool.active[i] = (!ac3 && mode == 2) || bits.get();
            members += tool.active[i];
        }
        bits.require(mode > 1 && members >= 2, "coupling participants");
        phase = !enhanced && mode == 2 && bits.get();
        const int h = tool.code = bits.get(4);
        if (enhanced) {
            const int first = h < 3 ? 2 * h : h < 13 ? h + 2 : 2 * h - 10;
            ecpl.split(bits, first, extension ? start_band + 3 : bits.get(4) + 7, 22, 9, ecpl_edge);
        } else {
            cpl.split(bits, h, extension ? start_band - 1 : bits.get(4) + 3, 18, 0, cpl_edge, ac3);
        }
    }
    auto& tool = current();
    bits.require(!extension || tool.bands.end() == spx.bands.begin(), "coupling/SPX boundary");
    if (enhanced) { interpolate = bits.get() != 0; }
    bool first = true, changed = false;
    for (int i = 0; i < channels; ++i) {
        if (!tool.active[i]) {
            tool.initialized[i] = false;
            continue;
        }
        const bool initial = !tool.initialized[i];
        const bool update = (!ac3 && initial) || bits.get();
        const bool angles = enhanced && !first && (initial || bits.get());
        bits.require(update || !initial, "initial cplcoe");
        const bool same_count = int(coords[i].size()) == tool.size();
        bits.require(update || same_count, "coordinate reuse");
        bits.require(!atsc || !enhanced || first || angles || same_count, "angle reuse");
        if (update) {
            const int master = enhanced ? 0 : bits.get(2);
            coords[i].resize(tool.size());
            for (auto& c : coords[i]) {
                if (enhanced) {
                    constexpr double levels[] = {1, 27. / 32, 23. / 32, 19. / 32};
                    const int q = bits.get(5);
                    c.amplitude = q == 31 ? 0 : std::ldexp(levels[q % 4], -(q / 4));
                } else {
                    c.amplitude = 8 * coordinate(bits, 4, master);
                }
            }
            changed = true;
        }
        if (angles) {
            if (atsc) {
                for (auto& c : coords[i]) {
                    c.angle = signed_value(bits.get(6), 6) / 32.;
                    c.chaos = std::round(-1e6 * bits.get(3) / 7) / 1e6;
                }
            } else {
                bits.skip(9 * (tool.size() - 1));
            }
        }
        if (enhanced) {
            if (first) {
                for (auto& c : coords[i]) { c.angle = c.chaos = 0; }
            }
            transient[i] = !first && bits.get();
        }
        first = false;
        tool.initialized[i] = true;
    }
    if (phase && changed) {
        for (int j = 0; j < cpl.size(); ++j) { flip[j] = bits.get() != 0; }
    }
}

void Parser::stereo() {
    info.blocks[block].rematrix = bits.pos;
    if (mode != 2) { return; }
    bits.field = "rematrix";
    remat_count = 4;
    if (enhanced) {
        const int h = ecpl.code;
        remat_count = h < 3 ? h : h < 5 ? 3 : 4;
    } else if (plans[block].coupled) {
        remat_count = cpl.code == 0 ? 2 : cpl.code < 3 ? 3 : 4;
    } else if (extension && spx.code < 2) {
        remat_count = 3;
    }
    if ((!ac3 && block == 0) || bits.get()) {
        for (int i = 0; i < remat_count; ++i) { remat[i] = bits.get() != 0; }
    } else {
        bits.require(block > 0, "initial rematstr");
    }
}

void Parser::exponents() {
    bits.field = "exponents";
    auto& plan = plans[block];
    info.blocks[block].exponents = bits.pos;
    order.clear();
    if (plan.coupled) { order.push_back(coupling); }
    for (int i = 0; i < channels; ++i) { order.push_back(i); }
    if (f.lfeon) { order.push_back(lfe); }
    for (int i : order) {
        if (ac3) { plan.exponent[i] = bits.get(i == lfe ? 1 : 2); }
        bits.require(plan.exponent[i] || coded[i].end, "initial exponent strategy");
    }
    for (int i : order) {
        auto& c = coded[i];
        int lo = 0, hi = c.end;
        if (i == coupling) {
            lo = current().bands.begin();
            hi = current().bands.end();
        } else if (i == lfe) {
            hi = 7;
        } else if (current().active[i]) {
            hi = current().bands.begin();
        } else if (spx.active[i]) {
            hi = spx.bands.begin();
        } else if (plan.exponent[i]) {
            const int bandwidth = bits.get(6);
            bits.require(bandwidth <= 60, "chbwcod");
            hi = 73 + 3 * bandwidth;
        }
        bits.require(plan.exponent[i] || (lo == c.first && hi == c.end), "exponent reuse range");
        c.first = lo;
        c.end = hi;
    }
    for (int i : order) {
        if (!plan.exponent[i]) { continue; }
        read_exponents(bits, coded[i], plan.exponent[i]);
        if (i < lfe) { bits.skip(2); }
    }
}

void Parser::allocation() {
    bits.field = "bit allocation";
    if (explicit_ba) {
        if (bits.get()) {
            constexpr int slow[] = {1344, 1240, 1144, 1040};
            constexpr int floors[] = {752, 688, 624, 560, 496, 368, 240, -2048};
            params.slow_decay = (15 + 2 * bits.get(2)) >> int(params.half_rate);
            params.fast_decay = (63 + 20 * bits.get(2)) >> int(params.half_rate);
            params.slow_gain = slow[bits.get(2)];
            const int knee = bits.get(2);
            params.knee = knee ? 1280 + 512 * knee : 0;
            params.floor = floors[bits.get(3)];
        } else {
            bits.require(block > 0, "initial baie");
        }
    }
    if (snr_mode && ((!ac3 && !block) || bits.get())) {
        params.coarse = bits.get(6);
        if (snr_mode == 1) {
            const int shared = bits.get(4);
            for (auto& c : coded) { c.fine = shared; }
        } else {
            for (int i : order) {
                coded[i].fine = bits.get(4);
                if (ac3) { coded[i].fast_gain = 128 * (1 + bits.get(3)); }
            }
        }
    }
    if (!ac3) {
        const bool present = fast_gain && bits.get();
        for (int i : order) { coded[i].fast_gain = present ? 128 * (1 + bits.get(3)) : 640; }
        if (!f.strmtyp) { bits.optional(10); }
    }
    const bool entering = plans[block].coupled && params.fast_leak < 0;
    if (plans[block].coupled) {
        if ((!ac3 && entering) || bits.get()) {
            params.fast_leak = 768 + 256 * bits.get(3);
            params.slow_leak = 768 + 256 * bits.get(3);
        }
        bits.require(params.fast_leak >= 0, "initial cplleake");
    }
    if (delta && bits.get()) {
        int modes[7]{};
        for (int i : order) {
            if (i == lfe) { continue; }
            const int code = modes[i] = bits.get(2);
            bits.require(code < 3 && (code || (block && !(entering && i == coupling))), "deltbae");
        }
        for (int i : order) {
            if (!modes[i]) { continue; }
            auto& segments = coded[i].delta;
            segments.clear();
            if (modes[i] == 1) {
                const int n = bits.get(3) + 1;
                for (int j = 0; j < n; ++j) {
                    const int offset = bits.get(5), length = bits.get(4), code = bits.get(3);
                    segments.push_back({offset, length, 128 * (code - 4 + (code >= 4))});
                }
            }
        }
    }
    if (skip && bits.get()) { info.blocks[block].skip = bits.skip(8 * bits.get(9)); }
    bool zero = params.coarse == 0;
    for (int i : order) {
        bits.require(coded[i].fine >= 0 && params.coarse >= 0, "initial SNR offset");
        zero &= coded[i].fine == 0;
    }
    for (int i : order) {
        if (!block || !coded[i].aht) { allocate(bits, params, coded[i], zero); }
    }
}

void Parser::mantissas() {
    bits.field = "mantissas";
    Quantizer quantizer;
    auto unpack = [&](int i, Spectrum& x) {
        auto& c = coded[i];
        const int start = bits.pos;
        if (c.aht && !block) { read_aht(bits, c); }
        for (int k = c.first; k < c.end; ++k) {
            const double value = c.aht ? c.transform[block][k] : quantizer.read(bits, c.bap[k]);
            x[k] = std::ldexp(value, -c.exponent[k]);
        }
        info.blocks[block].mantissas[i] = {start, bits.pos - start};
    };
    auto fill = [&](int i, const Channel& c, Spectrum& x) {
        if (!synthesize || !dither[i]) { return; }
        for (int k = c.first; k < c.end; ++k) {
            if (!c.bap[k]) { x[k] = std::ldexp(noise[i].uniform() / std::sqrt(2.), -c.exponent[k]); }
        }
    };
    Spectrum shared{};
    bool received = false;
    for (int i = 0; i < channels; ++i) {
        auto& channel = plane(i);
        unpack(i, channel.x);
        fill(i, coded[i], channel.x);
        if (!current().active[i]) { continue; }
        if (!received) {
            unpack(coupling, shared);
            received = true;
        }
        if (!synthesize) { continue; }
        Spectrum u = shared;
        fill(i, coded[coupling], u);
        if (enhanced && atsc) {
            channel.rotation = std::make_unique<Rotation>(
                Rotation{synthesize(u, false), interpolate, transient[i], current().bands.ranges, coords[i]});
            continue;
        }
        for (int j = 0; j < current().size(); ++j) {
            const auto [lo, hi] = current().bands.ranges[j];
            const double sign = phase && i == 1 && flip[j] ? -1 : 1;
            const double gain = sign * coords[i][j].amplitude;
            for (int k = lo; k < hi; ++k) { channel.x[k] = gain * u[k]; }
        }
    }
    if (f.lfeon) { unpack(lfe, plane(channels).x); }
    if (!synthesize) { return; }
    // ATSC rotation is deferred until lookahead is available. Its bins
    // start at the upper bound of this independent rematrix interval.
    constexpr int bounds[] = {13, 25, 37, 61, 253};
    for (int j = 0; j < remat_count; ++j) {
        if (!remat[j]) { continue; }
        const int end = std::min({bounds[j + 1], coded[0].end, coded[1].end});
        for (int k = bounds[j]; k < end; ++k) {
            double& left = plane(0).x[k];
            double& right = plane(1).x[k];
            const double difference = left - right;
            left += right;
            right = difference;
        }
    }
}

void Parser::audio_block() {
    auto& trace = info.blocks[block];
    trace.start = bits.pos;
    bits.field = "block prefix";
    for (int i = 0; i < channels; ++i) { plane(i).switched = switches && bits.get(); }
    for (int i = 0; i < channels; ++i) { dither[i] = !dithering || bits.get(); }
    for (int i = 0; i < programs; ++i) {
        if (bits.get()) { dynamic[i] = bits.get(8); }
        trace.dynrng[i] = dynamic[i];
    }
    if (!ac3) { extension_data(); }
    coupling_data();
    stereo();
    exponents();
    allocation();
    mantissas();
    trace.end = bits.pos;
    if (ac3) {
        const int boundary = 16 * int(f.size / 4 + f.size / 16);
        bits.require(block != 1 || bits.pos <= boundary, "AC-3 crc1 partition");
        bits.require(block != 5 || trace.start >= boundary, "AC-3 crc2 partition");
    }
}

void Parser::decode(Dithers& dithers, unsigned program) {
    auto speakers = positions(f);
    const bool mapped = speakers.size() == std::size_t(channels + f.lfeon);
    if (!mapped) {
        speakers = layouts[mode];
        if (f.lfeon) { speakers.push_back(S::LFE); }
    }
    out.mapped = mapped;
    out.dual = !mode;
    info.byte_offset = f.offset;
    info.bytes = int(f.size);
    info.stream_type = f.strmtyp;
    info.id = f.substreamid;
    info.blocks.resize(blocks);
    for (auto s : speakers) {
        Track track;
        track.speaker = s;
        track.blocks.resize(blocks);
        out.tracks.push_back(std::move(track));
    }
    info.crc_ok = valid_crc(bits.bytes, ac3);
    if (!info.crc_ok) {
        info.error = "CRC";
        return;
    }
    try {
        bits.require(ac3 || (f.bsid >= 11 && f.bsid <= 16), "bsid");
        bits.require(mapped, "chanmap count");
        const int total = bits.end;
        Bits tail{bits.bytes, total - 18, total, "auxdata"};
        if (tail.get()) {
            tail.pos = total - 32;
            const int n = tail.get(14);
            tail.require(n <= total - 32 - bits.pos, "auxdatal");
            info.aux = {total - 32 - n, n};
            bits.end = info.aux.bit;
        } else {
            bits.end = total - 18;
        }
        params.rate = f.data[4] >> 6;
        params.half_rate = params.rate == 3;
        if (params.half_rate) {
            params.rate = (f.data[4] >> 4) & 3;
            bits.require(atsc && params.rate < 3, "fscod2");
        }
        bsi();
        if (!ac3) { control(); }
        // Parsing a failed frame must not advance any persistent RNG.
        for (int i = 0; i < channels; ++i) {
            const Key key{out.slot(), speakers[i]};
            const auto it = dithers.find(key);
            noise[i] = it == dithers.end() ? Random{3 * seed(program, key) + 1} : it->second;
        }
        for (block = 0; block < blocks; ++block) { audio_block(); }
        for (int i = 0; i < channels; ++i) { dithers[{out.slot(), speakers[i]}] = noise[i]; }
    } catch (const Invalid& bad) {
        info.error = "block " + std::to_string(block) + " bit " + std::to_string(bad.bit) + " " + bad.field;
        info.aux = info.addbsi = {};
        for (auto& b : info.blocks) { b.skip = {}; }
        for (auto& track : out.tracks) {
            track.location = -1;
            track.blocks.clear();
            track.blocks.resize(blocks);
        }
    }
}

}  // namespace

Stream parse(const Frame& frame, int count, const RawOptions& options, Dithers& dithers,
             decltype(&synthesis) synthesize) {
    Stream result;
    Parser(frame, count, options, result, synthesize).decode(dithers, options.program);
    return result;
}

}  // namespace dekophony::eac3::detail

namespace dekophony::eac3 {

std::vector<SkipField> read_skip_fields(std::span<const std::uint8_t> bytes) {
    Frame f;
    if (!parse_syncframe_header(bytes.data(), bytes.size(), 0, &f) ||
        f.size != bytes.size() || f.strmtyp == 3) { return {}; }
    RawOptions options;
    const auto timing = detail::timing(f, options.standard);
    if (!timing.rate) { return {}; }
    // Reuse the actual audio syntax, including variable-length mantissas.
    // A fresh state and a null synthesis function isolate the metadata scan.
    detail::Dithers dithers;
    const auto stream = detail::parse(f, timing.count, options, dithers, nullptr);
    if (!stream.info.error.empty()) { return {}; }
    std::vector<SkipField> fields;
    for (const auto& block : stream.info.blocks) {
        const auto& s = block.skip;
        if (s.length) {
            fields.push_back({static_cast<std::size_t>(s.bit), static_cast<std::size_t>(s.length / 8)});
        }
    }
    return fields;
}

}  // namespace dekophony::eac3
