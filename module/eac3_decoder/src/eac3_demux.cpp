#include "demux_internal.h"
#include "eac3_syncframe.h"
#include "foundation/fs_utf8.h"

#include <cmath>
#include <tuple>

namespace dekophony::eac3::demux {
namespace detail {

Source::Source(const std::string& path) : file(fs_utf8::open_input(path)) {
    if (!file) fail("cannot open input: " + path, DEKOPHONY_ERR_INPUT_NOT_FOUND);
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size < 0) fail("cannot determine input size", DEKOPHONY_ERR_IO);
    length = static_cast<Offset>(size);
}

void Source::read(Offset pos, std::span<std::uint8_t> dst) {
    require(pos <= length && dst.size() <= length - pos, "read outside input");
    if (dst.empty()) return;
    if (!file.is_open() && !callback) {
        std::copy_n(memory.data() + pos, dst.size(), dst.data());
        return;
    }
    constexpr Offset page_size = 16384;
    while (!dst.empty()) {
        auto start = pos - pos % page_size;
        auto page = std::find_if(pages.begin(), pages.end(), [&](const Page& p) { return p.start == start; });
        if (page == pages.end()) {
            page = pages.begin() + (next++ % pages.size());
            page->start = start;
            page->data.resize(static_cast<std::size_t>(std::min(page_size, length - start)));
            if (callback) {
                auto remaining = std::span(page->data);
                while (!remaining.empty()) {
                    auto n = (*callback)(start + page->data.size() - remaining.size(), remaining);
                    if (!n || n > remaining.size()) fail("invalid source read length", DEKOPHONY_ERR_IO);
                    remaining = remaining.subspan(n);
                }
            } else {
                file.seekg(static_cast<std::streamoff>(start));
                if (!file.read(reinterpret_cast<char*>(page->data.data()),
                               static_cast<std::streamsize>(page->data.size())))
                    fail("short read at byte " + std::to_string(start), DEKOPHONY_ERR_IO);
            }
        }
        auto local = static_cast<std::size_t>(pos - start);
        auto n = std::min(dst.size(), page->data.size() - local);
        std::copy_n(page->data.data() + local, n, dst.data());
        dst = dst.subspan(n);
        pos += n;
    }
}

std::size_t Session::select() {
    const auto& tracks = report.tracks;
    bool protected_track = false;
    auto rank = [&](const Track& t) {
        return std::tuple{!options.language.empty() && t.language == options.language, t.enabled,
                          t.is_default};
    };
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        if (options.program && *options.program != t.program) continue;
        if (options.track && *options.track != t.id) continue;
        // MP4 muxers frequently disable every alternate audio track in tkhd.
        if (!t.eac3 || (!t.enabled && !options.track && report.format != Format::Mp4)) continue;
        if (t.protected_content) {
            protected_track = true;
            continue;
        }
        if (!report.selected || rank(t) > rank(selected())) report.selected = i;
    }
    if (!report.selected) {
        support(!protected_track, "E-AC-3 track is protected");
        fail("no matching clear E-AC-3 track");
    }
    return *report.selected;
}

unsigned frame_rate(const Frame& f) {
    return static_cast<unsigned>(eac3::detail::timing(f, Standard::Atsc2018).rate);
}
unsigned frame_blocks(const Frame& f) {
    return static_cast<unsigned>(eac3::detail::timing(f, Standard::Atsc2018).count);
}

void normalize(Bytes& b) {
    if (b.size() >= 2 && b[0] == 0x77 && b[1] == 0x0b) {
        require(b.size() % 2 == 0, "odd word-swapped E-AC-3 packet");
        for (std::size_t i = 0; i < b.size(); i += 2) std::swap(b[i], b[i + 1]);
    }
}

void Session::account(const Frame& f) {
    require(f.strmtyp != 3 && (f.bsid <= 8 || (f.bsid >= 11 && f.bsid <= 16)) && frame_rate(f),
            "invalid E-AC-3 stream type, bsid or sample rate");
    require(f.offset || (!f.substreamid && f.strmtyp != 1), "expected independent substream zero");
    enhanced |= f.codec != 0;
    auto& rate = report.sample_rate;
    if (!rate) rate = frame_rate(f);
    support(rate == frame_rate(f), "E-AC-3 sample rate changed within track");
    if (f.strmtyp == 1) {
        require(!converted && f.substreamid == dependents++, "invalid dependent substream order");
    } else {
        if (f.substreamid) require(f.substreamid == parent + 1, "invalid independent substream order");
        parent = f.substreamid;
        converted = f.strmtyp == 2;
        dependents = 0;
        if (!parent) {
            // A PES may begin in the previous access unit. Apply its anchor
            // only to an independent frame starting at or after that byte.
            while (!anchors.empty() && anchors.front().offset <= f.offset) {
                const Time tick = anchors.front().tick;
                anchors.pop_front();
                if (!origin) origin = Anchor{report.samples, tick};
                const auto elapsed = report.samples - origin->offset;
                const long double expected =
                    static_cast<long double>(elapsed) * selected().ticks_per_second / rate;
                const long double actual = static_cast<long double>(tick) - origin->tick;
                support(std::abs(actual - expected) <= precision + 0.5L, "discontinuous audio timestamps");
            }
            blocks = frame_blocks(f);
            report.samples += blocks * 256;
        }
    }
    require(blocks == frame_blocks(f), "inconsistent E-AC-3 substream timing");
    report.audio_frames = f.audio_frame_index + 1;
}

void Session::emit(Packet&& p) {
    const auto& track = selected();
    require(!p.payload.empty(), "empty audio packet");
    p.track = track.id;
    p.program = track.program;
    p.ticks_per_second = track.ticks_per_second;
    p.sequence = report.packets++;
    p.es_offset = consumed;
    if (p.pts && report.format != Format::Mp4) {
        support(anchors.size() < 4096, "too many unassigned timestamps");
        anchors.push_back({consumed, *p.pts});
    }
    if (!p.sequence && !p.config) p.config = track.config;

    // PES and raw chunk boundaries may bisect any syncframe. Keep the same reader
    // across packets, including when the last byte of a PES is a sync prefix.
    reader.push(p.payload.data(), p.payload.size());
    consumed += p.payload.size();
    Frame f;
    while (reader.next(&f) == FrameReader::Next::Ok) {
        account(f);
        // Leave erasure handling to the decoder, including in metadata-only jobs.
        p.damaged |= !eac3::detail::valid_crc({f.data, f.size}, !f.codec);
    }
    if (reader.error() != DEKOPHONY_OK) fail(reader.error_message(), reader.error());
    if (sink) {
        auto status = sink(std::move(p));
        if (!status.ok()) throw status;
    }
}

void Session::finish() {
    reader.finish();
    if (reader.next(nullptr) == FrameReader::Next::Fail) fail(reader.error_message(), reader.error());
    require(consumed && enhanced, "no E-AC-3 syncframes in selected track");
}

constexpr std::uint16_t eb3_header = 0x0110; // File type 1, 16-byte timecode header.
constexpr Offset eb3_header_bytes = 16;

static Transport identify(Source& s, Report& report) {
    Cursor c(s);
    auto magic = c.u32();
    if (magic == 0x1a45dfa3) {
        report.format = Format::Matroska;
    } else if ((magic >> 16) == 0x0b77 || (magic >> 16) == 0x770b) {
        report.format = Format::Elementary;
        report.swapped = (magic >> 16) == 0x770b;
    } else if ((magic >> 16) == eb3_header && s.length >= eb3_header_bytes + 2 &&
               Cursor(s, eb3_header_bytes, 2).u16() == FrameReader::kSyncword) {
        report.format = Format::Eb3;
    } else {
        // Top-level ISO boxes may precede ftyp or moov. Skip by size only.
        Cursor box(s);
        for (unsigned i = 0; i < 1024 && box.left() >= 8; ++i) {
            Offset n = box.u32();
            auto name = box.take(4).text();
            if (name == "ftyp" || name == "moov" || name == "styp" || name == "moof" || name == "mdat") {
                report.format = Format::Mp4;
                return {};
            }
            if (n == 1 && box.left() >= 8) {
                n = box.u64();
                if (n < 16) break;
                n -= 8;
            }
            if (n < 8 || n - 8 > box.left()) break;
            box.skip(n - 8);
        }
        auto layout = detect_transport(s);
        support(layout.stride != 0, "unrecognized input, expected E-AC-3, EB3, MP4, Matroska or MPEG-TS");
        report.format = Format::TransportStream;
        return layout;
    }
    return {};
}

static void eb3(Source& src, Session& session) {
    Cursor c(src);
    while (c.left()) {
        require(c.take(eb3_header_bytes).u16() == eb3_header, "invalid EB3 timecode header");
        const auto start = c.pos;
        // A single timecode covers the independent stream and its substreams.
        // Follow declared lengths only. Neither sync words nor timestamps are
        // unique inside compressed audio.
        bool enhanced = false;
        do {
            std::uint8_t header[12]; // Includes the longest dependent channel map.
            const auto n = static_cast<std::size_t>(std::min<Offset>(sizeof(header), c.left()));
            if (n < 6) fail("truncated EB3 syncframe header", DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
            src.read(c.pos, {header, n});
            Frame f;
            require(parse_syncframe_header(header, n, 0, &f), "invalid EB3 syncframe header");
            const bool first = f.strmtyp != 1 && f.substreamid == 0;
            require(first == (c.pos == start), "EB3 timecode does not align with an audio frame");
            enhanced |= f.codec != 0;
            c.skip(f.size);
        } while (c.left() >= 2 && Cursor(src, c.pos, 2).u16() == FrameReader::kSyncword);
        require(enhanced, "missing E-AC-3 substream after EB3 core");
        Packet p;
        p.source.push_back({start, c.pos - start});
        p.payload = Cursor(src, start, c.pos - start).bytes();
        session.emit(std::move(p));
    }
}

static void elementary(Source& src, Session& session) {
    Track t;
    t.codec = "E-AC-3";
    t.eac3 = true;
    session.report.tracks.push_back(std::move(t));
    session.select();
    if (session.report.format == Format::Eb3) return eb3(src, session);
    Cursor c(src);
    while (c.left()) {
        const auto chunk = c.take(std::min<Offset>(c.left(), 65536));
        Packet p;
        p.source.push_back({chunk.pos, chunk.left()});
        p.payload = chunk.bytes();
        if (session.report.swapped) {
            require(p.payload.size() % 2 == 0, "truncated word-swapped E-AC-3 input");
            for (std::size_t i = 0; i < p.payload.size(); i += 2) std::swap(p.payload[i], p.payload[i + 1]);
        }
        session.emit(std::move(p));
    }
}

template <class Fn> static Status run(Report& report, Fn&& fn) {
    report = {};
    try {
        fn();
        return Status::success();
    } catch (const Status& status) { return status; } catch (const std::bad_alloc&) {
        return Status::fail(DEKOPHONY_ERR_OUT_OF_MEMORY, "input", "demux allocation failed");
    }
}

Status probe(const std::string& path, Report& report) {
    return run(report, [&] {
        Source s(path);
        identify(s, report);
    });
}

static void read(Source& s, const Options& opt, Report& r, const Sink& cb) {
    auto layout = identify(s, r);
    Session session(opt, r, cb);
    if (!opt.initialization.empty() || !opt.init_path.empty()) {
        require(r.format == Format::Mp4, "initialization segment requires MP4");
        require(opt.initialization.empty() || opt.init_path.empty(), "duplicate MP4 initialization sources");
    }
    switch (r.format) {
    case Format::Elementary:
    case Format::Eb3:
        elementary(s, session);
        break;
    case Format::Mp4:
        mp4(s, session);
        break;
    case Format::Matroska:
        matroska(s, session);
        break;
    case Format::TransportStream:
        transport(s, session, layout);
        break;
    default:
        fail("unknown input format");
    }
    session.finish();
}

} // namespace detail

Status read_file(const std::string& path, const Options& opt, Report& r, const Sink& cb) {
    return detail::run(r, [&] {
        detail::Source s(path);
        detail::read(s, opt, r, cb);
    });
}
Status read_memory(std::span<const std::uint8_t> data, const Options& opt, Report& r, const Sink& cb) {
    return detail::run(r, [&] {
        detail::Source s(data);
        detail::read(s, opt, r, cb);
    });
}
Status read_at(std::uint64_t size, const ReadAt& source, const Options& opt, Report& r, const Sink& cb) {
    return detail::run(r, [&] {
        detail::require(bool(source) && size <= INT64_MAX, "invalid seekable source");
        detail::Source s(size, source);
        detail::read(s, opt, r, cb);
    });
}
} // namespace dekophony::eac3::demux
