#include "demux_internal.h"

#include <map>

namespace dekophony::eac3::demux::detail {

Transport detect_transport(Source& src) {
    auto prefix = Cursor(src, 0, std::min<Offset>(src.length, 65536)).bytes();
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (prefix[i] != 0x47) continue;
        for (unsigned stride : {188, 192, 204}) {
            if (i + 2 * stride + 188 > prefix.size()) continue;
            bool valid = true;
            for (auto j = i; j + 188 <= prefix.size() && j < i + stride * 5; j += stride) {
                if (prefix[j] != 0x47 || !(prefix[j + 3] & 0x30)) {
                    valid = false;
                    break;
                }
            }
            if (valid) return {stride, i};
        }
    }
    return {};
}

namespace {

using Core = std::array<std::uint8_t, 188>;
struct Payload {
    View bytes;
    Offset pos;
    bool start;
};

struct Continuity {
    int last = -1;
    Core previous{};
    Payload unpack(const Core& p, Offset pos, bool audio) {
        require(!(p[1] & 0x80), "TS transport error indicator");
        support(!(p[3] & 0xc0), "scrambled TS payload");
        unsigned afc = (p[3] >> 4) & 3;
        require(afc, "invalid TS adaptation control");
        unsigned begin = 4;
        if (afc & 2) {
            begin = 5 + p[4];
            require((afc == 2 && begin == 188) || (afc == 3 && begin < 188),
                    "invalid TS adaptation field length");
            if (p[4]) {
                const auto flags = p[5];
                unsigned cursor =
                    6 + ((flags & 0x10) ? 6 : 0) + ((flags & 8) ? 6 : 0) + ((flags & 4) ? 1 : 0);
                for (auto mask : {2, 1}) {
                    if (!(flags & mask)) continue;
                    require(cursor < begin, "missing TS adaptation field length");
                    cursor += 1 + p[cursor];
                }
                require(cursor <= begin, "truncated TS adaptation field");
            }
            if (p[4] && (p[5] & 0x80)) {
                support(!audio || last < 0, "discontinuous TS audio");
                last = -1;
            }
        }
        if (!(afc & 1)) return {};
        int counter = p[3] & 15;
        if (last == counter && p == previous) return {};
        if (last >= 0 && counter != ((last + 1) & 15))
            fail("TS continuity error at byte " + std::to_string(pos));
        last = counter;
        previous = p;
        return {View(p).subspan(begin), pos + begin, (p[1] & 0x40) != 0};
    }
};

std::uint32_t crc32(View b) {
    std::uint32_t crc = 0xffffffff;
    for (auto byte : b) {
        crc ^= std::uint32_t(byte) << 24;
        for (unsigned bit = 0; bit < 8; ++bit) crc = (crc << 1) ^ ((crc >> 31) ? 0x04c11db7 : 0);
    }
    return crc;
}

// A pointer_field can terminate a previous section and introduce several new ones.
struct Sections {
    Continuity continuity;
    Bytes partial;

    template <class Callback> void accept(Payload payload, Callback&& accept_section) {
        auto data = payload.bytes;
        if (data.empty()) return;
        auto append = [&](View& input) {
            while (!input.empty()) {
                std::size_t n = 3;
                if (partial.size() >= 3) {
                    n += ((partial[1] & 15) << 8) | partial[2];
                    require(n >= 12 && n <= 1024, "invalid TS section size");
                }
                auto take = std::min(n - partial.size(), input.size());
                partial.insert(partial.end(), input.begin(), input.begin() + take);
                input = input.subspan(take);
                if (n > 3 && partial.size() == n) {
                    require(crc32(partial) == 0, "PAT/PMT CRC mismatch");
                    accept_section(partial);
                    partial.clear();
                    break;
                }
            }
        };
        if (payload.start) {
            unsigned pointer = data[0];
            data = data.subspan(1);
            require(pointer <= data.size(), "invalid PSI pointer field");
            if (!partial.empty()) {
                auto prev = data.first(pointer);
                append(prev);
                require(partial.empty(), "truncated PSI section");
            }
            data = data.subspan(pointer);
        } else if (partial.empty()) return;
        while (!data.empty() && (!partial.empty() || data.front() != 0xff)) append(data);
    }
};

struct Table {
    int active = -1, pending = -1;
    std::vector<Bytes> parts;
    std::size_t complete = 0;
    bool ready(const Bytes& section) {
        if (!(section[5] & 1)) return false;
        auto version = (section[5] >> 1) & 31;
        if (active == version) return false;
        const unsigned index = section[6], count = section[7] + 1;
        require(index < count, "invalid PSI section index");
        if (pending != version) {
            pending = version;
            parts.assign(count, {});
            complete = 0;
        }
        require(count == parts.size(), "inconsistent PSI section count");
        if (parts[index].empty()) ++complete;
        parts[index] = section;
        if (complete != count) return false;
        active = version;
        pending = -1;
        return true;
    }
};

struct Descriptors {
    bool hdmv = false, enhanced = false, registration = false, protected_content = false;
    std::string language;
};
Descriptors descriptors(Cursor c) {
    Descriptors d;
    while (c.left()) {
        auto tag = c.u8();
        auto length = c.u8();
        auto v = c.take(length);
        if (tag == 5 && length >= 4) {
            auto name = v.take(4).text();
            d.hdmv |= name == "HDMV";
            d.registration |= name == "EAC3";
        } else if (tag == 0x7a) {
            require(length >= 1, "truncated DVB enhanced AC-3 descriptor");
            d.enhanced = true;
        } else if (tag == 0x0a && length >= 4 && d.language.empty()) d.language = v.take(3).text();
        else if (tag == 9) d.protected_content = true;
    }
    return d;
}

struct Program {
    unsigned pid = 0;
    Table table;
    std::vector<Track> streams;
};

struct Psi {
    Table pat;
    std::map<unsigned, Sections> assemblers;
    std::map<std::uint16_t, Program> programs;
    std::optional<Track> chosen;
    std::optional<std::uint16_t> requested;
    explicit Psi(const Options& options) : requested(options.program) { assemblers.try_emplace(0); }

    void association(const Bytes& section) {
        if (!pat.ready(section)) return;
        std::map<std::uint16_t, Program> updated;
        std::map<unsigned, Sections> active;
        for (const auto& part : pat.parts) {
            Source s(part);
            Cursor c(s, 8, part.size() - 12);
            while (c.left()) {
                auto id = c.u16();
                auto pid = unsigned(c.u16() & 8191);
                if (!id || (requested && id != *requested)) continue;
                require(pid && pid != 8191 && !updated.contains(id), "invalid PAT program");
                support(updated.size() < 256, "TS program limit exceeded");
                if (auto it = programs.find(id); it != programs.end() && it->second.pid == pid)
                    updated.emplace(id, std::move(it->second));
                updated[id].pid = pid;
                active.try_emplace(pid);
            }
        }
        if (chosen)
            support(updated.contains(chosen->program) && updated[chosen->program].table.active >= 0,
                    "selected TS program changed");
        programs = std::move(updated);
        // The active PID 0 assembler is on the call stack and must stay in place.
        for (auto it = assemblers.begin(); it != assemblers.end();) {
            if (it->first && !active.contains(it->first)) it = assemblers.erase(it);
            else ++it;
        }
        assemblers.merge(active);
        pat.parts.clear();
    }

    void mapping(unsigned pid, const Bytes& section) {
        auto id = static_cast<std::uint16_t>((section[3] << 8) | section[4]);
        auto it = programs.find(id);
        if (it == programs.end() || it->second.pid != pid) return;
        auto& program = it->second;
        if (!program.table.ready(section)) return;
        std::vector<Track> updated;
        for (const auto& part : program.table.parts) {
            require(part.size() >= 16, "truncated PMT");
            Source s(part);
            Cursor c(s, 8, part.size() - 12);
            auto pcr_pid = static_cast<std::uint16_t>(c.u16() & 8191);
            auto length = c.u16() & 4095;
            auto common = descriptors(c.take(length));
            while (c.left()) {
                Track t;
                auto type = c.u8();
                t.id = c.u16() & 8191;
                require(t.id && t.id != 8191, "invalid PMT elementary PID");
                t.program = id;
                t.pcr_pid = pcr_pid;
                t.ticks_per_second = 90000;
                auto n = c.u16() & 4095;
                auto info = c.take(n);
                auto d = descriptors(info);
                t.language = d.language;
                t.protected_content = common.protected_content || d.protected_content;
                t.codec = "stream_type " + std::to_string(type);
                t.config = info.bytes();
                t.eac3 = type == 0x87 || (type == 6 && (d.enhanced || d.registration)) ||
                         (common.hdmv && (type == 0x84 || type == 0xa1));
                t.is_default = type != 0xa1;
                support(updated.size() < max_tracks, "too many TS streams");
                updated.push_back(std::move(t));
            }
        }
        if (chosen && chosen->program == id) {
            auto found = std::find_if(updated.begin(), updated.end(),
                                      [&](const Track& t) { return t.id == chosen->id; });
            support(found != updated.end() && found->eac3 && !found->protected_content &&
                        found->config == chosen->config && found->codec == chosen->codec,
                    "selected TS elementary stream changed");
        }
        program.streams = std::move(updated);
        program.table.parts.clear();
    }

    void accept(unsigned pid, const Core& packet, Offset pos) {
        auto it = assemblers.find(pid);
        if (it == assemblers.end()) return;
        auto& a = it->second;
        a.accept(a.continuity.unpack(packet, pos, false), [&](const Bytes& section) {
            require(section[0] == (pid ? 2 : 0) && (section[1] & 0x80), "unexpected PAT/PMT section");
            if (!pid) association(section);
            else mapping(pid, section);
        });
    }

    bool ready() const {
        return !programs.empty() && std::all_of(programs.begin(), programs.end(), [](const auto& pair) {
            return pair.second.table.active >= 0;
        });
    }
};

Time timestamp(View b, unsigned prefix, std::optional<Time> previous) {
    require(b.size() >= 5 && unsigned(b[0] >> 4) == prefix && (b[0] & b[2] & b[4] & 1),
            "invalid PES timestamp");
    Time value = (Time((b[0] >> 1) & 7) << 30) | (Time(b[1]) << 22) | (Time(b[2] >> 1) << 15) | (b[3] << 7) |
                 (b[4] >> 1);
    if (!previous) return value;
    constexpr Time half = Time{1} << 32, mask = 2 * half - 1;
    auto delta = ((value - (*previous & mask) + half) & mask) - half;
    return add(*previous, delta);
}

struct Pes {
    Session& out;
    Continuity continuity;
    Bytes data;
    std::vector<Range> ranges;
    std::optional<Time> pts, dts;
    explicit Pes(Session& session) : out(session) {}

    void emit() {
        require(data.size() >= 9 && (data[6] & 0xc0) == 0x80, "invalid PES header");
        support(!(data[6] & 0x30), "scrambled PES audio");
        auto flags = data[7] >> 6;
        std::size_t skip = 9 + data[8];
        require(skip < data.size() && flags != 1, "invalid PES header length or flags");
        auto extra = View(data).subspan(9, data[8]);
        Packet p;
        if (flags) {
            pts = timestamp(extra, flags, pts);
            p.pts = pts;
            dts = flags == 3 ? timestamp(extra.subspan(5), 1, dts ? dts : pts) : *pts;
            p.dts = dts;
        }
        p.payload.assign(data.begin() + skip, data.end());
        for (auto r : ranges) {
            auto n = std::min<Offset>(skip, r.length);
            skip -= static_cast<std::size_t>(n);
            if (r.length > n) p.source.push_back({r.offset + n, r.length - n});
        }
        out.emit(std::move(p));
        data.clear();
        ranges.clear();
    }

    void accept(const Core& packet, Offset pos) {
        auto v = continuity.unpack(packet, pos, true);
        if (v.bytes.empty()) return;
        if (v.start) require(data.empty(), "new PES before previous packet ended");
        else if (data.empty()) {
            require(!out.report.packets, "unexpected PES continuation");
            return; // The file may start in a previous PES.
        }
        data.insert(data.end(), v.bytes.begin(), v.bytes.end());
        ranges.push_back({v.pos, v.bytes.size()});
        if (data.size() < 6) return;
        auto id = data[3];
        require(!data[0] && !data[1] && data[2] == 1 &&
                    (id == 0xbd || id == 0xfd || (id >= 0xc0 && id <= 0xdf)),
                "invalid audio PES start code or stream ID");
        std::size_t expected = 6 + (data[4] << 8) + data[5];
        support(expected > 6, "unbounded audio PES");
        if (data.size() < expected) return;
        if (data.size() > expected) {
            require(std::all_of(data.begin() + expected, data.end(), [](auto b) { return b == 255; }),
                    "unexpected bytes after PES");
            ranges.back().length -= data.size() - expected;
            data.resize(expected);
        }
        emit();
    }
};

} // namespace

void transport(Source& src, Session& session, Transport layout) {
    Psi psi(session.options);
    Core packet;
    auto read = [&](Offset pos) {
        src.read(pos, packet);
        require(packet[0] == 0x47, "TS synchronization lost");
        return unsigned(((packet[1] & 31) << 8) | packet[2]);
    };
    // Discover the PMTs before committing to a PID. Replay from the original
    // physical phase so audio interleaved among program tables is not lost.
    constexpr Offset probe_limit = 32u << 20;
    Offset pos = layout.sync;
    for (; pos + 188 <= src.length && pos < probe_limit; pos += layout.stride) {
        auto pid = read(pos);
        psi.accept(pid, packet, pos);
        if (psi.ready()) break;
    }
    require(psi.ready(), "no complete PAT/PMT for requested program in TS probe range");
    auto& tracks = session.report.tracks;
    for (auto& [id, p] : psi.programs) {
        support(tracks.size() + p.streams.size() <= max_tracks, "too many TS elementary streams");
        tracks.insert(tracks.end(), p.streams.begin(), p.streams.end());
    }
    session.select();
    psi.chosen = session.selected();
    Pes pes(session);
    auto discovered = pos;
    for (pos = layout.sync; pos + 188 <= src.length; pos += layout.stride) {
        auto pid = read(pos);
        if (pid == psi.chosen->id) pes.accept(packet, pos);
        else if (pos > discovered) psi.accept(pid, packet, pos);
    }
    auto tail = layout.stride == 192 ? 4 : 0;
    if (pos - tail != src.length || !pes.data.empty())
        fail("truncated TS or PES packet", DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
}

} // namespace dekophony::eac3::demux::detail
