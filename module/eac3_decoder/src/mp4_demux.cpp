#include "demux_internal.h"

#include <iterator>
#include <map>

namespace dekophony::eac3::demux::detail {
namespace {

constexpr std::uint32_t tag(const char (&s)[5]) {
    return (static_cast<unsigned>(s[0]) << 24) | (s[1] << 16) | (s[2] << 8) | s[3];
}

struct Box {
    Offset start;
    std::uint32_t type;
    Cursor body;
};

Box next(Cursor& c) {
    support(++c.src->elements <= max_entries, "MP4 box limit exceeded");
    const auto start = c.pos;
    Offset size = c.u32();
    const auto type = c.u32();
    if (size == 1) size = c.u64();
    else if (!size) size = c.end - start;
    if (type == tag("uuid")) c.skip(16);
    require(size >= c.pos - start && size <= c.end - start, "invalid MP4 box size");
    return {start, type, c.take(size - (c.pos - start))};
}

Cursor child(Cursor c, std::uint32_t type, bool required = true) {
    while (c.left()) {
        auto b = next(c);
        if (b.type == type) return b.body;
    }
    if (required) fail("missing required MP4 box");
    return {};
}

bool version(Cursor& c) {
    const auto v = c.u8();
    support(v <= 1, "unsupported MP4 box version");
    c.skip(3);
    return v == 1;
}

std::uint32_t timescale(Cursor& c) {
    c.skip(version(c) ? 16 : 8);
    auto rate = c.u32();
    require(rate != 0, "zero MP4 timescale");
    return rate;
}

struct Description {
    Cursor dec3;
    std::uint16_t reference = 0;
    bool encrypted = false;
};
struct Tables {
    Cursor stbl, edits, refs;
    std::vector<Description> descriptions;
};
struct Defaults {
    std::uint32_t desc = 1, duration = 0, size = 0;
};

void entries(Cursor stsd, Track& track, Tables& tables) {
    stsd.skip(4);
    auto n = stsd.u32();
    support(n <= 256, "too many MP4 sample descriptions");
    for (unsigned i = 0; i < n; ++i) {
        auto [start, type, entry] = next(stsd);
        auto& desc = tables.descriptions.emplace_back();
        if (track.codec.empty()) track.codec = Cursor(*entry.src, start + 4, 4).text();
        if (type != tag("ec-3") && type != tag("enca")) continue;
        entry.skip(6);
        desc.reference = entry.u16();
        auto v = entry.u16();
        support(v <= 2, "unsupported MP4 audio sample entry version");
        entry.skip(v == 0 ? 18 : v == 1 ? 34 : 54);
        auto protection = child(entry, tag("sinf"), false);
        desc.encrypted = type == tag("enca") || protection;
        if (type == tag("enca") && (!protection || child(protection, tag("frma")).u32() != tag("ec-3")))
            continue;
        desc.dec3 = child(entry, tag("dec3"), false);
        if (!track.eac3 || (track.protected_content && !desc.encrypted)) {
            track.eac3 = true;
            track.protected_content = desc.encrypted;
            track.codec = "ec-3";
            if (desc.dec3) track.config = desc.dec3.bytes(max_config);
        }
    }
    require(!stsd.left(), "inconsistent stsd entry count");
}

Tables parse_track(Cursor trak, Track& track) {
    Tables tables;
    auto tkhd = child(trak, tag("tkhd"));
    auto flags = tkhd.u32();
    support((flags >> 24) <= 1, "unsupported tkhd version");
    track.enabled = (flags & 1) != 0;
    track.is_default = track.enabled;
    tkhd.skip((flags >> 24) ? 16 : 8);
    track.id = tkhd.u32();
    require(track.id != 0, "zero MP4 track ID");
    auto mdia = child(trak, tag("mdia"));
    auto hdlr = child(mdia, tag("hdlr"));
    hdlr.skip(8);
    track.codec = hdlr.take(4).text();
    if (track.codec != "soun") return tables;
    auto mdhd = child(mdia, tag("mdhd"));
    auto v = mdhd;
    track.ticks_per_second = timescale(mdhd);
    mdhd.skip(v.u8() ? 8 : 4);
    auto lang = mdhd.u16();
    for (int shift : {10, 5, 0}) track.language += static_cast<char>(96 + ((lang >> shift) & 31));
    auto minf = child(mdia, tag("minf"));
    auto dinf = child(minf, tag("dinf"), false);
    tables.refs = child(dinf, tag("dref"), false);
    tables.stbl = child(minf, tag("stbl"));
    track.codec.clear();
    entries(child(tables.stbl, tag("stsd")), track, tables);
    tables.edits = child(child(trak, tag("edts"), false), tag("elst"), false);
    return tables;
}

Time edit_offset(Cursor edits, std::uint32_t movie, std::uint32_t media) {
    if (!edits) return 0;
    bool wide = version(edits);
    auto count = edits.u32();
    support(count <= 2, "complex MP4 edit list");
    Offset empty = 0;
    for (unsigned i = 0; i < count; ++i) {
        Offset duration = wide ? edits.u64() : edits.u32();
        Time base = wide ? std::bit_cast<Time>(edits.u64()) : edits.i32();
        support(edits.u32() == 0x10000, "non-unit MP4 edit rate");
        if (base == -1 && !i) {
            empty = duration;
            continue;
        }
        support(base >= 0 && i + 1 == count, "unsupported MP4 edit sequence");
        require(empty / movie <= Offset(INT64_MAX) / media, "MP4 edit overflow");
        auto lead = empty / movie * media + ((empty % movie) * media + movie / 2) / movie;
        return add(as_time(lead), -base);
    }
    support(!count, "empty MP4 edit list");
    return 0;
}

struct Program {
    unsigned fscod, bsid, acmod, lfe, dependents;
};
std::vector<Program> configuration(View b) {
    require(b.size() >= 5, "invalid dec3 configuration");
    std::vector<Program> programs;
    const unsigned count = 1 + (b[1] & 7);
    b = b.subspan(2);
    for (unsigned i = 0; i < count; ++i) {
        require(b.size() >= 3, "truncated dec3 program");
        unsigned dep = (b[2] >> 1) & 15;
        require(dep <= 8 && (!dep || b.size() >= 4), "invalid dec3 dependent configuration");
        programs.push_back({unsigned(b[0] >> 6), unsigned((b[0] >> 1) & 31), unsigned((b[1] >> 1) & 7),
                            unsigned(b[1] & 1), dep});
        b = b.subspan(dep ? 4 : 3);
    }
    return programs;
}

void validate_sample(View bytes, const std::vector<Program>& cfg, unsigned scale) {
    unsigned blocks[8][9]{};
    int parent = -1;
    while (!bytes.empty()) {
        Frame f;
        require(parse_syncframe_header(bytes.data(), bytes.size(), 0, &f) && f.size <= bytes.size(),
                "truncated E-AC-3 syncframe in MP4 sample");
        auto id = f.substreamid;
        bool dependent = f.strmtyp == 1;
        if (!dependent) {
            require((parent >= 0 || !id) && id < cfg.size(), "invalid independent program in MP4 sample");
            parent = id;
            auto& p = cfg[id];
            require(p.bsid == f.bsid && p.fscod == unsigned(f.data[4] >> 6) && p.acmod == f.acmod &&
                        p.lfe == f.lfeon,
                    "dec3 and E-AC-3 header disagree");
        }
        require(parent >= 0 && (!dependent || id < cfg[parent].dependents),
                "unexpected MP4 dependent substream");
        require(frame_rate(f) == scale, "MP4 timescale and E-AC-3 sample rate disagree");
        auto& total = blocks[parent][dependent ? id + 1 : 0];
        total += frame_blocks(f);
        require(total <= 6, "too many blocks in MP4 sample");
        bytes = bytes.subspan(f.size);
    }
    for (std::size_t i = 0; i < cfg.size(); ++i)
        for (unsigned j = 0; j <= cfg[i].dependents; ++j)
            require(blocks[i][j] == 6, "incomplete E-AC-3 program in MP4 sample");
}

struct Movie {
    Source& src;
    Session& session;
    Tables tables;
    std::map<Offset, Offset> media;
    std::map<Offset, Defaults> defaults;
    std::vector<Program> config;
    unsigned active = 0;
    Time clock = 0, edit = 0;
    bool shortened = false;
    Movie(Source& s, Session& out) : src(s), session(out) {}

    void metadata(Cursor moov) {
        auto mvhd = child(moov, tag("mvhd"));
        auto scale = timescale(mvhd);
        std::vector<Tables> tracks;
        Offset config_bytes = 0;
        while (moov.left()) {
            auto box = next(moov);
            if (box.type == tag("trak")) {
                support(tracks.size() < max_tracks, "too many MP4 tracks");
                auto& list = session.report.tracks;
                Track t;
                tracks.push_back(parse_track(box.body, t));
                config_bytes += t.config.size();
                support(config_bytes <= max_track_data, "MP4 track configuration limit exceeded");
                require(std::none_of(list.begin(), list.end(),
                                     [&](const Track& other) { return other.id == t.id; }),
                        "duplicate MP4 track ID");
                list.push_back(std::move(t));
            } else if (box.type == tag("mvex")) {
                while (box.body.left()) {
                    auto b = next(box.body);
                    if (b.type != tag("trex")) continue;
                    auto t = b.body;
                    t.skip(4);
                    auto id = t.u32();
                    support(defaults.size() < max_tracks, "too many trex records");
                    require(defaults.emplace(id, Defaults{t.u32(), t.u32(), t.u32()}).second,
                            "duplicate trex");
                    t.skip(4);
                }
            }
        }
        tables = std::move(tracks[session.select()]);
        edit = edit_offset(tables.edits, scale, session.selected().ticks_per_second);
    }

    void select_description(unsigned index, Packet& packet) {
        require(index && index <= tables.descriptions.size(), "invalid sample description index");
        if (index == active) return;
        auto d = tables.descriptions[index - 1];
        support(!d.encrypted, "protected MP4 audio sample");
        require(bool(d.dec3), "missing ec-3 / dec3 description");
        auto refs = tables.refs;
        require(bool(refs), "missing MP4 data references");
        refs.skip(4);
        require(d.reference && d.reference <= refs.u32(), "invalid data reference index");
        for (unsigned i = 1; i < d.reference; ++i) next(refs);
        auto ref = next(refs);
        support(ref.type == tag("url ") && (ref.body.u32() & 1), "external MP4 media reference");
        packet.config = d.dec3.bytes(max_config);
        config = configuration(*packet.config);
        active = index;
    }

    void sample(Offset pos, unsigned size, unsigned duration, unsigned desc, Time cto) {
        auto it = media.upper_bound(pos);
        require(it != media.begin(), "MP4 sample before first mdat");
        const auto end = std::prev(it)->second;
        require(pos < end && size && size <= end - pos, "MP4 sample outside mdat");
        require(session.consumed <= src.length - size, "MP4 index reuses media data beyond input size");
        // Some muxers signal end padding with a shorter final table entry.
        // Preserve that timeline duration while validating all six coded blocks.
        require(!shortened && duration && duration <= 1536, "invalid E-AC-3 MP4 sample duration");
        shortened = duration != 1536;
        Packet p;
        select_description(desc, p);
        p.description = desc;
        p.dts = add(clock, edit);
        p.pts = add(*p.dts, cto);
        p.duration = duration;
        clock = add(clock, duration);
        p.source.push_back({pos, size});
        p.payload = Cursor(src, pos, size).bytes();
        normalize(p.payload);
        validate_sample(p.payload, config, session.selected().ticks_per_second);
        session.emit(std::move(p));
    }
};

// Walk run-length tables alongside chunk and size tables. No per-sample index.
struct Runs {
    Cursor c;
    unsigned remaining = 0;
    Time value = 0;
    bool signed_values = false;
    bool composition;
    explicit Runs(Cursor table, bool is_composition = false) : c(table), composition(is_composition) {
        if (!c) return;
        signed_values = version(c);
        auto count = c.u32();
        support(count <= max_entries, "MP4 timing table limit exceeded");
        require((composition || !signed_values) && 8ull * count == c.left(),
                composition ? "invalid MP4 ctts table" : "invalid MP4 stts table");
    }
    Time pop() {
        while (!remaining) {
            // Remuxed M4A files can have a partial ctts. Missing offsets
            // default to zero (PTS = DTS), even after a nonzero run.
            if (!c.left()) {
                require(composition, "MP4 stts covers too few samples");
                return 0;
            }
            remaining = c.u32();
            require(remaining || composition, "zero length MP4 stts run");
            value = signed_values ? Time(c.i32()) : Time(c.u32());
        }
        --remaining;
        return value;
    }
    bool done() const { return !remaining && !c.left(); }
};

void ordinary(Movie& m) {
    auto stbl = m.tables.stbl;
    auto sizes = child(stbl, tag("stsz"), false);
    unsigned fixed = 0, bits = 32;
    if (sizes) {
        sizes.skip(4);
        fixed = sizes.u32();
    } else {
        sizes = child(stbl, tag("stz2"), false);
        if (!sizes && !m.defaults.empty()) return;
        sizes.skip(7);
        bits = sizes.u8();
        require(bits == 4 || bits == 8 || bits == 16, "invalid stz2 field_size");
    }
    const auto count = sizes.u32();
    support(count <= max_entries, "MP4 sample count limit exceeded");
    require(sizes.left() == (fixed ? 0 : (Offset(count) * bits + 7) / 8), "invalid MP4 sample size table");
    auto offsets = child(stbl, tag("stco"), false);
    const bool wide = !offsets;
    if (wide) offsets = child(stbl, tag("co64"));
    offsets.skip(4);
    auto chunks = offsets.u32();
    require(chunks <= count && offsets.left() == Offset(chunks) * (wide ? 8 : 4),
            "invalid MP4 chunk offsets");
    Runs times(child(stbl, tag("stts"))), cto(child(stbl, tag("ctts"), false), true);
    auto sc = child(stbl, tag("stsc"));
    sc.skip(4);
    auto entries = sc.u32();
    require(entries <= chunks && sc.left() == 12ull * entries, "invalid stsc count");
    unsigned change = entries ? sc.u32() : 0;
    require(!chunks || change == 1, "stsc does not start at chunk 1");
    unsigned per_chunk = 0, desc = 0, index = 0, nibble = 0;
    for (unsigned i = 1; i <= chunks; ++i) {
        if (i == change) {
            per_chunk = sc.u32();
            desc = sc.u32();
            change = --entries ? sc.u32() : 0;
            require(per_chunk && (!entries || (change > i && change <= chunks)), "invalid stsc run");
        }
        Offset pos = wide ? offsets.u64() : offsets.u32();
        require(per_chunk <= count - index, "too many MP4 samples");
        for (unsigned j = 0; j < per_chunk; ++j, ++index) {
            auto n = fixed;
            if (!fixed && bits == 4) {
                if (!(index & 1)) nibble = sizes.u8();
                n = (index & 1) ? (nibble & 15) : (nibble >> 4);
            } else if (!fixed) n = static_cast<unsigned>(sizes.number(bits / 8));
            m.sample(pos, n, static_cast<unsigned>(times.pop()), desc, cto.pop());
            pos += n;
        }
    }
    // Extra ctts offsets have no corresponding sample. Only stts must
    // cover exactly the number of samples in the size and chunk tables.
    require(index == count && times.done(), "inconsistent MP4 sample count");
}

Offset traf(Movie& m, Cursor body, Offset moof, Offset previous) {
    auto tfhd = child(body, tag("tfhd"));
    auto flags = tfhd.u32();
    auto id = tfhd.u32();
    bool selected = id == m.session.selected().id;
    auto it = m.defaults.find(id);
    require(it != m.defaults.end(), "missing trex defaults for fragment");
    auto d = it->second;
    Offset base = (flags & 1) ? tfhd.u64() : (flags & 0x020000) ? moof : previous;
    if (flags & 2) d.desc = tfhd.u32();
    if (flags & 8) d.duration = tfhd.u32();
    if (flags & 16) d.size = tfhd.u32();
    if (flags & 32) tfhd.skip(4);
    require(!tfhd.left(), "invalid tfhd length");
    if (selected) {
        auto tfdt = child(body, tag("tfdt"), false);
        if (tfdt) {
            Time t = version(tfdt) ? as_time(tfdt.u64()) : tfdt.u32();
            support(!m.session.report.packets || t == m.clock, "discontinuous MP4 decode timeline");
            m.clock = t;
        } else support(m.session.report.packets != 0, "missing first tfdt timestamp");
    }
    Offset pos = base;
    while (body.left()) {
        auto b = next(body);
        if (b.type != tag("trun")) continue;
        auto c = b.body;
        auto f = c.u32();
        auto count = c.u32();
        support(count <= max_entries && (f >> 24) <= 1, "unsupported trun version or count");
        require(!count || !(flags & 0x10000), "nonempty duration-is-empty fragment");
        if (f & 1) {
            auto delta = c.i32();
            Time start = add(as_time(base), delta);
            require(start >= 0, "negative fragment offset");
            pos = static_cast<Offset>(start);
        }
        if (f & 4) c.skip(4);
        require(c.left() == 4ull * count * std::popcount(f & 0xf00u), "invalid trun length");
        // Later traf boxes can inherit the end of an unselected track.
        if (!selected && !(f & 0x200)) {
            auto length = Offset(count) * d.size;
            require(pos <= m.src.length && length <= m.src.length - pos, "fragment extends outside file");
            pos += length;
            continue;
        }
        for (unsigned i = 0; i < count; ++i) {
            auto duration = (f & 0x100) ? c.u32() : d.duration;
            auto size = (f & 0x200) ? c.u32() : d.size;
            if (f & 0x400) c.skip(4);
            Time cto = 0;
            if (f & 0x800) cto = (f >> 24) ? Time(c.i32()) : Time(c.u32());
            require(pos <= m.src.length && size <= m.src.length - pos, "fragment sample outside file");
            if (selected) m.sample(pos, size, duration, d.desc, cto);
            pos += size;
        }
    }
    return pos;
}

} // namespace

void mp4(Source& src, Session& session) {
    Source init = session.options.init_path.empty() ? Source(session.options.initialization)
                                                    : Source(session.options.init_path);
    require(session.options.init_path.empty() || init.length, "empty MP4 initialization");
    Movie m(src, session);
    Cursor moov;
    if (init.length) moov = child(Cursor(init), tag("moov"));
    Cursor c(src);
    bool fragments = false;
    while (c.left()) {
        auto box = next(c);
        if (box.type == tag("moov")) {
            require(!moov, "duplicate MP4 initialization");
            moov = box.body;
        } else if (box.type == tag("mdat")) {
            support(m.media.size() < (1u << 20), "MP4 media range limit exceeded");
            m.media.emplace(box.body.pos, box.body.end);
        } else if (box.type == tag("moof")) fragments = true;
    }
    if (!moov) {
        session.report.needs_init = fragments;
        fail(fragments ? "MP4 media segment needs matching initialization" : "missing MP4 moov");
    }
    m.metadata(moov);
    if (!init.length) ordinary(m);
    if (!fragments) return;
    std::optional<std::uint32_t> sequence;
    c = Cursor(src);
    while (c.left()) {
        auto box = next(c);
        if (box.type != tag("moof")) continue;
        auto mfhd = child(box.body, tag("mfhd"));
        mfhd.skip(4);
        auto n = mfhd.u32();
        support(!sequence || n == *sequence + 1, "discontinuous MP4 fragment sequence");
        sequence = n;
        auto end = box.start;
        while (box.body.left()) {
            auto b = next(box.body);
            if (b.type == tag("traf")) end = traf(m, b.body, box.start, end);
        }
    }
}

} // namespace dekophony::eac3::demux::detail
