#include "demux_internal.h"

#include <cmath>
#include <map>

namespace dekophony::eac3::demux::detail {
namespace {

constexpr unsigned segment = 0x18538067, info = 0x1549a966, tracks = 0x1654ae6b, cluster = 0x1f43b675;

struct Vint {
    Offset value;
    unsigned width;
    bool unknown() const { return value == (Offset{1} << (7 * width)) - 1; }
};

Vint vint(Cursor& c, unsigned limit = 8, bool id = false) {
    unsigned first = c.u8();
    require(first != 0, "invalid EBML variable-length integer");
    unsigned width = 1, mark = 128;
    while (!(first & mark)) {
        ++width;
        mark >>= 1;
    }
    require(width <= limit, "EBML integer exceeds declared size");
    Offset v = id ? first : (first & (mark - 1));
    for (unsigned i = 1; i < width; ++i) v = (v << 8) | c.u8();
    return {v, width};
}

struct Element {
    unsigned id;
    Cursor data;
    Offset number() const {
        auto c = data;
        require(c.left() <= 8, "oversized EBML integer");
        return c.left() ? c.number(static_cast<unsigned>(c.left())) : 0;
    }
    Time signed_number() const {
        Offset bits = number();
        if (data.left() && data.left() < 8) {
            auto sign = Offset{1} << (data.left() * 8 - 1);
            bits = (bits ^ sign) - sign;
        }
        return std::bit_cast<Time>(bits);
    }
    double real() const {
        require(data.left() == 4 || data.left() == 8, "invalid EBML floating-point number");
        if (data.left() == 4) return std::bit_cast<float>(static_cast<std::uint32_t>(number()));
        return std::bit_cast<double>(number());
    }
};

bool top_level(Offset id) {
    return id == cluster || id == tracks || id == info || id == 0x114d9b74 || id == 0x1c53bb6b ||
           id == 0x1941a469 || id == 0x1043a770 || id == 0x1254c367 || id == segment || id == 0x1a45dfa3;
}

struct Ebml {
    unsigned id_limit = 4, size_limit = 8;

    Element next(Cursor& c, bool allow_segment = false, bool allow_cluster = false) const {
        support(++c.src->elements <= max_entries, "EBML element limit exceeded");
        auto id = static_cast<unsigned>(vint(c, id_limit, true).value);
        auto size = vint(c, size_limit);
        if (!size.unknown()) return {id, c.take(size.value)};
        if (id == segment && allow_segment) return {id, c.take(c.left())};
        require(id == cluster && allow_cluster, "unknown EBML size on invalid element");
        // Locate the next level-one element only at a child boundary.
        auto start = c.pos;
        while (c.left()) {
            auto look = c;
            if (top_level(vint(look, id_limit, true).value)) break;
            next(c);
        }
        return {id, Cursor(*c.src, start, c.pos - start)};
    }

    Cursor open(Source& src) {
        Cursor file(src);
        auto header = next(file);
        require(header.id == 0x1a45dfa3, "missing EBML header");
        std::string doc;
        while (header.data.left()) {
            auto e = next(header.data);
            if (e.id == 0x4282) doc = e.data.text();
            if (e.id == 0x42f2) {
                require(e.number() == 4, "invalid Matroska maximum ID length");
            } else if (e.id == 0x42f3) {
                auto n = e.number();
                require(n && n <= 8, "invalid Matroska maximum size length");
                size_limit = static_cast<unsigned>(n);
            }
        }
        support(doc == "matroska", "expected Matroska DocType");
        Cursor result;
        while (file.left()) {
            auto e = next(file, true);
            if (e.id == segment) {
                support(!result, "multiple Matroska segments");
                result = e.data;
            }
        }
        require(bool(result), "missing Matroska segment");
        return result;
    }
};

struct AudioTrack {
    bool lacing = true, unsupported = false;
    Time duration = 0, delay = 0;
    double scale = 1;
    Bytes prefix;
};

void encodings(const Ebml& ebml, Cursor list, AudioTrack& audio, Track& track) {
    struct Encoding {
        Offset scope = 1;
        Bytes prefix;
    };
    std::map<Offset, Encoding> enc;
    while (list.left()) {
        auto e = ebml.next(list);
        if (e.id != 0x6240) continue;
        Offset order = 0, algo = 0;
        Encoding value;
        while (e.data.left()) {
            auto field = ebml.next(e.data);
            if (field.id == 0x5031) order = field.number();
            else if (field.id == 0x5032) value.scope = field.number();
            else if (field.id == 0x5035 || (field.id == 0x5033 && field.number() == 1))
                track.protected_content = true;
            else if (field.id == 0x5034) {
                while (field.data.left()) {
                    auto sub = ebml.next(field.data);
                    if (sub.id == 0x4254) algo = sub.number();
                    if (sub.id == 0x4255) value.prefix = sub.data.bytes(max_config);
                }
            }
        }
        audio.unsupported |= algo != 3 || !value.scope || value.scope > 3;
        support(enc.size() < 16, "too many Matroska content encodings");
        require(enc.emplace(order, std::move(value)).second, "duplicate content encoding order");
    }
    // Inverting highest order first prepends lower-order headers on the outside.
    for (auto it = enc.rbegin(); it != enc.rend(); ++it) {
        auto& value = it->second;
        if (value.scope & 1)
            audio.prefix.insert(audio.prefix.begin(), value.prefix.begin(), value.prefix.end());
        if (value.scope & 2)
            track.config.insert(track.config.begin(), value.prefix.begin(), value.prefix.end());
        support(audio.prefix.size() <= max_config && track.config.size() <= max_config,
                "Matroska header too large");
    }
}

AudioTrack parse_track(const Ebml& ebml, Cursor fields, Track& t) {
    AudioTrack audio;
    t.is_default = true;
    t.language = "eng";
    Offset type = 0;
    Cursor transforms;
    std::string language;
    while (fields.left()) {
        auto e = ebml.next(fields);
        switch (e.id) {
        case 0xd7:
            t.id = e.number();
            break;
        case 0x73c5:
            t.uid = e.number();
            break;
        case 0x83:
            type = e.number();
            break;
        case 0x86:
            t.codec = e.data.text();
            break;
        case 0x88:
            t.is_default = e.number() != 0;
            break;
        case 0xb9:
            t.enabled = e.number() != 0;
            break;
        case 0x9c:
            audio.lacing = e.number() != 0;
            break;
        case 0x22b59c:
            t.language = e.data.text();
            break;
        case 0x22b59d:
            language = e.data.text();
            break;
        case 0x23e383:
            audio.duration = as_time(e.number());
            break;
        case 0x23314f:
            audio.scale = e.real();
            break;
        case 0x56aa:
            audio.delay = as_time(e.number());
            break;
        case 0xe1:
            while (e.data.left()) {
                auto field = ebml.next(e.data);
                if (field.id == 0xb5) {
                    auto rate = field.real();
                    require(rate > 0 && std::isfinite(rate), "invalid Matroska sampling frequency");
                    t.declared_sample_rate = rate;
                } else if (field.id == 0x9f) {
                    auto count = field.number();
                    require(count && count <= UINT32_MAX, "invalid Matroska channel count");
                    t.declared_channels = static_cast<std::uint32_t>(count);
                }
            }
            break;
        case 0x63a2:
            if (e.data.left() <= max_config) t.config = e.data.bytes(max_config);
            else audio.unsupported = true;
            break;
        case 0x6d80:
            transforms = e.data;
            break;
        }
    }
    require(t.id && type && !t.codec.empty(), "missing mandatory Matroska track fields");
    if (!language.empty()) t.language = language;
    t.ticks_per_second = 1000000000;
    t.eac3 = type == 2 && t.codec == "A_EAC3";
    if (t.eac3) encodings(ebml, transforms, audio, t);
    return audio;
}

std::vector<Offset> unlace(Cursor& block, unsigned mode) {
    if (!mode) return {block.left()};
    const unsigned count = 1 + block.u8();
    require(count >= 2, "invalid single-frame lace");
    if (mode == 2) {
        require(block.left() % count == 0, "uneven Matroska fixed lacing");
        return std::vector<Offset>(count, block.left() / count);
    }
    std::vector<Offset> lengths;
    Offset sum = 0;
    for (unsigned i = 1; i < count; ++i) {
        Offset size = 0;
        if (mode == 1) {
            unsigned byte;
            do {
                byte = block.u8();
                size += byte;
                support(size <= max_packet, "Xiph lace too large");
            } while (byte == 255);
        } else {
            auto v = vint(block);
            if (i == 1) size = v.value;
            else {
                auto bias = (Time{1} << (v.width * 7 - 1)) - 1;
                auto n = as_time(lengths.back()) + as_time(v.value) - bias;
                require(n > 0, "non-positive EBML lace size");
                size = static_cast<Offset>(n);
            }
        }
        require(size && size <= max_packet && size <= block.left() && sum <= block.left() - size,
                "invalid lace size");
        lengths.push_back(size);
        sum += size;
    }
    require(sum < block.left(), "empty final Matroska lace");
    lengths.push_back(block.left() - sum);
    return lengths;
}

Time ns(long double value) {
    require(std::isfinite(value) && value >= -0x1p63 && value < 0x1p63, "Matroska timestamp out of range");
    return std::llround(value);
}

Time frame_duration(View packet) {
    unsigned samples = 0, rate = 0;
    while (!packet.empty()) {
        Frame f;
        require(parse_syncframe_header(packet.data(), packet.size(), 0, &f) && f.size <= packet.size(),
                "invalid Matroska E-AC-3 frame");
        if (f.strmtyp != 1 && !f.substreamid) {
            samples += 256 * frame_blocks(f);
            rate = frame_rate(f);
        }
        packet = packet.subspan(f.size);
    }
    return rate ? ns(1e9L * samples / rate) : 0;
}

struct Block {
    Cursor data, state;
    Time duration = 0, padding = 0;
};

void emit_block(Session& out, const AudioTrack& track, Offset scale, Time timestamp, Block block) {
    auto& c = block.data;
    if (vint(c).value != out.selected().id) return;
    auto rel = std::bit_cast<std::int16_t>(c.u16());
    auto mode = (c.u8() >> 1) & 3;
    require(!mode || track.lacing, "Matroska track forbids lacing");
    auto lengths = unlace(c, mode);
    Time pts = add(ns((static_cast<long double>(timestamp) + rel * track.scale) * scale), -track.delay);
    for (std::size_t i = 0; i < lengths.size(); ++i) {
        auto frame = c.take(lengths[i]);
        require(frame.left() && frame.left() <= max_packet - track.prefix.size(),
                "invalid Matroska frame length");
        Packet p;
        p.source.push_back({frame.pos, frame.left()});
        p.payload = track.prefix;
        p.payload.resize(track.prefix.size() + static_cast<std::size_t>(frame.left()));
        frame.src->read(frame.pos, std::span(p.payload).subspan(track.prefix.size()));
        normalize(p.payload);
        p.pts = p.dts = pts;
        p.lace_count = static_cast<std::uint16_t>(lengths.size());
        p.lace_index = static_cast<std::uint16_t>(i);
        if (!i && block.duration)
            p.block_duration_ns = ns(static_cast<long double>(block.duration) * scale * track.scale);
        if (!i && block.state) p.config = block.state.bytes(max_config);
        if ((block.padding < 0 && !i) || (block.padding > 0 && i + 1 == lengths.size()))
            p.discard_padding_ns = block.padding;
        auto duration = frame_duration(p.payload);
        if (p.block_duration_ns && lengths.size() == 1) duration = *p.block_duration_ns;
        else if (!duration) duration = track.duration;
        if (duration) p.duration = duration;
        pts = add(pts, duration);
        out.emit(std::move(p));
    }
}

void read_cluster(const Ebml& ebml, Cursor c, Session& out, const AudioTrack& track, Offset scale) {
    auto look = c;
    std::optional<Time> timestamp;
    while (look.left() && !timestamp) {
        auto e = ebml.next(look);
        if (e.id == 0xe7) timestamp = as_time(e.number());
    }
    require(timestamp.has_value(), "Matroska cluster lacks timestamp");
    while (c.left()) {
        auto e = ebml.next(c);
        Block b;
        if (e.id == 0xa3) b.data = e.data;
        else if (e.id == 0xa0) {
            while (e.data.left()) {
                auto field = ebml.next(e.data);
                switch (field.id) {
                case 0xa1:
                    require(!b.data, "duplicate Matroska Block");
                    b.data = field.data;
                    break;
                case 0x9b:
                    b.duration = as_time(field.number());
                    break;
                case 0x75a2:
                    b.padding = field.signed_number();
                    break;
                case 0xa4:
                    b.state = field.data;
                    break;
                }
            }
            require(bool(b.data), "BlockGroup lacks Block");
        } else continue;
        emit_block(out, track, scale, *timestamp, b);
    }
}

} // namespace

void matroska(Source& src, Session& session) {
    Ebml ebml;
    auto body = ebml.open(src);
    auto c = body;
    Offset scale = 1000000;
    auto& list = session.report.tracks;
    std::vector<AudioTrack> audio;
    Offset config_bytes = 0;
    while (c.left()) {
        auto e = ebml.next(c, false, true);
        if (e.id == info) {
            while (e.data.left()) {
                auto field = ebml.next(e.data);
                if (field.id == 0x2ad7b1) scale = field.number();
            }
        } else if (e.id == tracks) {
            while (e.data.left()) {
                auto entry = ebml.next(e.data);
                if (entry.id != 0xae) continue;
                support(audio.size() < max_tracks, "too many Matroska tracks");
                Track t;
                audio.push_back(parse_track(ebml, entry.data, t));
                config_bytes += t.config.size() + audio.back().prefix.size();
                support(config_bytes <= max_track_data, "Matroska track configuration limit exceeded");
                require(std::none_of(list.begin(), list.end(),
                                     [&](const Track& other) { return t.id == other.id; }),
                        "duplicate Matroska track number");
                list.push_back(std::move(t));
            }
        } else support(e.id != segment && e.id != 0x1a45dfa3, "multiple Matroska segments");
    }
    const auto& selected = audio[session.select()];
    support(!selected.unsupported, "unsupported Matroska compression or configuration");
    require(scale && selected.scale > 0 && std::isfinite(selected.scale), "invalid Matroska timestamp scale");
    session.precision = scale;
    while (body.left()) {
        auto e = ebml.next(body, false, true);
        if (e.id == cluster) read_cluster(ebml, e.data, session, selected, scale);
    }
}

} // namespace dekophony::eac3::demux::detail
