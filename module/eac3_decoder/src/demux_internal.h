#pragma once

#include "dekophony/eac3_demux.h"
#include "dekophony/eac3_reader.h"

#include <algorithm>
#include <array>
#include <bit>
#include <deque>
#include <fstream>
#include <utility>

namespace dekophony::eac3::demux::detail {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
using Offset = std::uint64_t;
using Time = std::int64_t;
constexpr Offset max_packet = 16u << 20;
constexpr Offset max_config = 1u << 20;
constexpr Offset max_track_data = 16u << 20;
constexpr Offset max_tracks = 1024;
constexpr Offset max_entries = 1u << 26;

[[noreturn]] inline void fail(std::string reason, dekophony_error code = DEKOPHONY_ERR_INPUT_FORMAT) {
    throw Status::fail(code, "input", std::move(reason));
}
inline void require(bool valid, const char* reason) {
    if (!valid) fail(reason);
}
inline void support(bool valid, const char* reason) {
    if (!valid) fail(reason, DEKOPHONY_ERR_NOT_SUPPORTED);
}
inline Time as_time(Offset v) {
    require(v <= INT64_MAX, "timestamp out of range");
    return static_cast<Time>(v);
}
inline Time add(Time a, Time b) {
    require(b >= 0 ? a <= INT64_MAX - b : a >= INT64_MIN - b, "timestamp overflow");
    return a + b;
}
inline Offset be(View bytes) {
    Offset result = 0;
    for (auto c : bytes) result = (result << 8) | c;
    return result;
}

// Keep a few independent pages hot when sample tables and media are far apart.
class Source {
public:
    explicit Source(const std::string& path);
    explicit Source(View v) : length(v.size()), memory(v) {}
    Source(Offset size, const ReadAt& input) : length(size), callback(&input) {}
    void read(Offset pos, std::span<std::uint8_t> dst);
    Offset length = 0;
    Offset elements = 0;

private:
    struct Page {
        Offset start = UINT64_MAX;
        Bytes data;
    };
    std::array<Page, 12> pages{};
    std::size_t next = 0;
    std::ifstream file;
    View memory;
    const ReadAt* callback = nullptr;
};

struct Cursor {
    Source* src = nullptr;
    Offset pos = 0, end = 0;
    Cursor() = default;
    explicit Cursor(Source& s) : src(&s), end(s.length) {}
    Cursor(Source& s, Offset begin, Offset length) : src(&s), pos(begin) {
        require(begin <= s.length && length <= s.length - begin, "range outside input");
        end = begin + length;
    }
    explicit operator bool() const { return src != nullptr; }
    Offset left() const { return end - pos; }
    void skip(Offset count) {
        if (count > left())
            fail("truncated structure at byte " + std::to_string(pos), DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
        pos += count;
    }
    Cursor take(Offset count) {
        auto part = *this;
        skip(count);
        part.end = pos;
        return part;
    }
    Offset number(unsigned width) {
        std::uint8_t b[8];
        require(width && width <= 8, "invalid integer width");
        auto start = take(width).pos;
        src->read(start, {b, width});
        return be({b, width});
    }
    std::uint8_t u8() { return static_cast<std::uint8_t>(number(1)); }
    std::uint16_t u16() { return static_cast<std::uint16_t>(number(2)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(number(4)); }
    std::int32_t i32() { return std::bit_cast<std::int32_t>(u32()); }
    Offset u64() { return number(8); }
    Bytes bytes(Offset limit = max_packet) const {
        support(left() <= limit, "container data exceeds size limit");
        Bytes b(static_cast<std::size_t>(left()));
        src->read(pos, b);
        return b;
    }
    std::string text(Offset limit = 256) const {
        auto b = bytes(limit);
        while (!b.empty() && !b.back()) b.pop_back();
        return std::string(b.begin(), b.end());
    }
};

struct Session {
    const Options& options;
    Report& report;
    const Sink& sink;
    FrameReader reader;
    bool enhanced = false;
    Offset consumed = 0;
    unsigned parent = 0, dependents = 0, blocks = 0;
    bool converted = false;
    struct Anchor {
        Offset offset;
        Time tick;
    };
    std::deque<Anchor> anchors;
    std::optional<Anchor> origin;
    Offset precision = 1;
    Session(const Options& opts, Report& r, const Sink& cb) : options(opts), report(r), sink(cb) {}
    std::size_t select();
    Track& selected() { return report.tracks.at(report.selected.value()); }
    void emit(Packet&& packet);
    void account(const Frame& frame);
    void finish();
};

struct Transport {
    unsigned stride = 0;
    Offset sync = 0;
};
Transport detect_transport(Source& src);
void transport(Source& src, Session& session, Transport layout);
void matroska(Source& src, Session& session);
void mp4(Source& src, Session& session);
Status probe(const std::string& path, Report& report);
unsigned frame_rate(const Frame& f);
unsigned frame_blocks(const Frame& f);
void normalize(Bytes& data);

} // namespace dekophony::eac3::demux::detail
