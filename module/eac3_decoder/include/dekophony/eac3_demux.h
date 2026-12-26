#pragma once

#include "dekophony/status.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dekophony::eac3::demux {

enum class Format { Unknown, Elementary, Mp4, Matroska, TransportStream, Eb3 };

struct Options {
    // Native track_ID, TrackNumber or PID. An explicit selection must match.
    std::optional<std::uint64_t> track;
    std::optional<std::uint16_t> program;
    std::string language;
    std::string init_path;                        // Alternative to an in-memory initialization segment.
    std::span<const std::uint8_t> initialization; // Borrowed MP4 init segment for this call.
};

struct Track {
    std::uint64_t id = 0;
    std::uint64_t uid = 0;
    std::uint16_t program = 0;
    std::optional<std::uint16_t> pcr_pid;
    std::optional<double> declared_sample_rate;
    std::optional<std::uint32_t> declared_channels;
    std::string codec, language;
    bool eac3 = false, enabled = true, is_default = false, protected_content = false;
    std::uint32_t ticks_per_second = 0; // Matroska timestamps are normalized to ns.
    std::vector<std::uint8_t> config;
};

struct Range {
    std::uint64_t offset, length;
};

struct Packet {
    // A complete MP4 sample, unlaced Matroska frame, PES payload, EB3 audio
    // frame (without its timecode header) or raw byte chunk.
    // A PES timestamp anchors the first new access unit that starts in this packet.
    std::vector<std::uint8_t> payload;
    std::vector<Range> source;
    std::uint64_t sequence = 0, track = 0, es_offset = 0;
    std::uint16_t program = 0;
    std::uint32_t ticks_per_second = 0, description = 1;
    std::optional<std::int64_t> pts, dts, duration;
    // BlockDuration belongs to the whole lace and appears only on its first packet.
    std::optional<std::int64_t> block_duration_ns;
    std::uint16_t lace_index = 0, lace_count = 1;
    std::int64_t discard_padding_ns = 0;
    bool damaged = false;
    // Present on the first packet and on changes. May be an empty configuration.
    std::optional<std::vector<std::uint8_t>> config;
};

struct Report {
    Format format = Format::Unknown;
    std::vector<Track> tracks;
    std::optional<std::size_t> selected;
    std::uint64_t packets = 0, audio_frames = 0, samples = 0;
    std::uint32_t sample_rate = 0;
    bool swapped = false, needs_init = false;
};

// The sink may take ownership of each packet. A failed sink stops the read.
// Treat output as provisional until successful completion (including EOF checks).
using Sink = std::function<Status(Packet&&)>;
Status read_file(const std::string& path, const Options& options, Report& report, const Sink& sink);
Status read_memory(std::span<const std::uint8_t> bytes, const Options& options, Report& report,
                   const Sink& sink);

// A seekable source with a known extent. Short reads advance by the returned
// byte count. A zero return before the declared end is an I/O failure.
using ReadAt = std::function<std::size_t(std::uint64_t, std::span<std::uint8_t>)>;
Status read_at(std::uint64_t size, const ReadAt& source, const Options& options, Report& report,
               const Sink& sink);

} // namespace dekophony::eac3::demux
