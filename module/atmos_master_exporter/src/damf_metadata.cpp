#include "damf_metadata.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <ostream>

#include "foundation/bed_channels.h"
#include "foundation/geometry.h"
#include "foundation/metadata_timing.h"
#include "dekophony_version.h"

namespace dekophony::atmos {
namespace {

// The LFE-only presentation uses sparse IDs (3, 10 onwards). For conventional
// beds, use consecutive IDs in track order as written by the conversion tool.
std::uint32_t first_object_id(const BedLayout& bed) {
    return bed.count == 1 ? 10u : bed.count;
}

std::uint32_t bed_id(const BedLayout& bed, std::uint32_t track) {
    return bed.count == 1 ? 3u : track;
}

const char* mode_name(BinauralMode mode) {
    switch (mode) {
        case BinauralMode::Off: return "off";
        case BinauralMode::Near: return "near";
        case BinauralMode::Far: return "far";
        // Conversion Tool 2.1.2 rejects "mid" and writes "undefined" when
        // converting an ADM track with mode 3. This leaves the reader default.
        case BinauralMode::Mid:
        default: return "undefined";
    }
}

const char* zone_name(std::uint8_t zone) {
    constexpr const char* names[] = {
        "all", "no back", "no sides", "center back", "screen only", "surround only"};
    return zone < 6 ? names[zone] : "all";
}

// A basename may contain whitespace, '#', ':' or a quote. Always use a
// double-quoted YAML scalar and preserve UTF-8 bytes.
std::string quoted_filename(const std::string& filename) {
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : filename) {
        if (c < 32 || c == 127) {
            result += "\\x";
            result += hex[c >> 4];
            result += hex[c & 15u];
        } else {
            if (c == '"' || c == '\\') { result += '\\'; }
            result += static_cast<char>(c);
        }
    }
    return result + '"';
}

}  // namespace

void write_damf_manifest(std::ostream& out, const std::string& filename, const MasterLayout& layout) {
    const auto& bed = layout.bed;
    out.imbue(std::locale::classic());
    out << "version: 0.5.1\npresentations:\n  - type: home\n    simplified: false\n"
        << "    metadata: " << quoted_filename(filename + ".metadata") << '\n'
        << "    audio: " << quoted_filename(filename + ".audio") << '\n'
        << "    offset: 0\n    fps: 24\n";
    if (bed.count == 1) { out << "    scBedConfiguration: [3]\n"; }
    out << "    creationTool: " DEKOPHONY_PRODUCT_NAME "\n"
        << "    creationToolVersion: " DEKOPHONY_VERSION_STRING "\n"
        << "    bedInstances:\n      - channels:\n";
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out << "          - channel: " << bed[i].label << "\n            ID: " << bed_id(bed, i) << '\n';
    }
    out << (layout.objects.empty() ? "    objects: []\n" : "    objects:\n");
    for (std::uint32_t i = 0; i < layout.objects.size(); ++i) {
        out << "      - ID: " << first_object_id(bed) + i << '\n';
    }
}

bool DamfMetadata::State::operator==(const State& other) const {
    return xyz[0] == other.xyz[0] && xyz[1] == other.xyz[1] && xyz[2] == other.xyz[2] &&
           gain == other.gain && size == other.size && importance == other.importance &&
           zone == other.zone && active == other.active && snap == other.snap &&
           elevation == other.elevation && bypass == other.bypass;
}

void DamfMetadata::submit(const audio::ObjectAudioFrameView& frame) {
    if (tracks_.empty()) { tracks_.resize(frame.object_count); }
    if (!frame.metadata) { return; }
    const auto& scene = *frame.metadata;
    const auto indices = audio::object_indices(scene);
    for (std::size_t slot = 0; slot < tracks_.size(); ++slot) {
        auto& track = tracks_[slot];
        for (std::size_t b = 0; b < scene.blocks.size(); ++b) {
            const auto& block = scene.blocks[b];
            auto start = timing::align_metadata_sample(static_cast<std::int64_t>(frame.pts_samples) +
                frame.outer_offset + block.block_offset_samples + frame.object_delay_samples);
            start = std::max<std::int64_t>(0, start);
            // The first snapshot defines the state at the start of the master.
            // Later targets use the shared frame clock and include the delay once.
            if (track.empty()) { start = 0; }
            while (!track.empty() && track.back().start >= start) { track.pop_back(); }
            State target = track.empty() ? State{} : track.back().target;
            if (slot >= indices.size()) {
                target.active = false;
                target.gain = 0;
            } else {
                const auto index = indices[slot];
                const auto& element = scene.objects[index];
                const auto& r = element.blocks[b].render;
                target.active = !r.not_active;
                target.gain = target.active ? r.gain_q / 4096.0 : 0.0;
                target.importance = std::clamp(r.priority_q / 32767.0, 0.0, 1.0);
                target.snap = r.snap;
                target.elevation = r.enable_elevation;
                target.zone = r.zone_idx;
                const auto size = r.size_mode == 2 ? std::max({r.size_q[0], r.size_q[1], r.size_q[2]})
                                                  : r.size_mode == 1 ? r.size_q[0] : 0;
                target.size = std::clamp(size / 32767.0, 0.0, 1.0);
                if (scene.has_trim) {
                    target.bypass = index < audio::kMaxSlots && scene.trim.disable_per_object[index];
                }
                if (element.kind == audio::ObjectKind::kBed && index < scene.program.bed_labels.size()) {
                    bed::bed_channel_adm_position(scene.program.bed_labels[index], target.xyz);
                } else if (target.active) {
                    geometry::q_to_adm_xyz(r.qx, r.qy, r.enable_elevation ? r.qz : 0,
                                           &target.xyz[0], &target.xyz[1], &target.xyz[2]);
                }
            }
            if (track.empty() || !(track.back().target == target)) {
                track.push_back({start, track.empty() ? 0u : block.ramp_duration_samples, target});
            }
        }
    }
}

std::uint64_t DamfMetadata::write(std::ostream& out, const MasterLayout& layout, std::int64_t samples,
                                  BinauralMode binaural_mode) const {
    const auto& bed = layout.bed;
    out.imbue(std::locale::classic());
    out << std::setprecision(12) << "sampleRate: 48000\nevents:\n";
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out << "  - ID: " << bed_id(bed, i) << "\n    samplePos: 0\n    active: true\n"
            << "    importance: 1\n    gain: 0\n    rampLength: 0\n    trimBypass: false\n"
            << "    headTrackMode: undefined\n    binauralRenderMode: "
            << mode_name(bed.binaural_mode(i, binaural_mode)) << '\n';
    }

    // Merge the sparse tracks in (sample, ID) order without building a second
    // full timeline or buffering the YAML string. Keep interrupted ramp origins.
    struct Cursor {
        std::size_t index = 0;
        std::int64_t sample = 0;
        State origin;
    };
    std::vector<Cursor> cursors(layout.objects.size());
    std::uint64_t rows = 0;
    const Change initial{0, 0, {}};
    while (out && !cursors.empty()) {
        const auto next = std::min_element(cursors.begin(), cursors.end(),
            [](const Cursor& a, const Cursor& b) { return a.sample < b.sample; });
        const auto slot = static_cast<std::size_t>(next - cursors.begin());
        auto& cursor = *next;
        const auto sample = cursor.sample;
        if (sample >= samples) { break; }
        const auto& object = layout.objects[slot];
        const auto& track = tracks_[object.source];
        const auto& change = track.empty() ? initial : track[cursor.index];
        const auto& target = change.target;
        const auto& origin = cursor.origin;
        const auto end = change.start + change.ramp;
        const auto until = cursor.index + 1 < track.size()
                               ? std::min(samples, track[cursor.index + 1].start) : samples;
        auto interpolate = [&](std::int64_t pos) {
            if (pos >= end) { return target; }
            const double t = static_cast<double>(pos - change.start) / change.ramp;
            State s = target;
            for (int axis = 0; axis < 3; ++axis) {
                s.xyz[axis] = origin.xyz[axis] + t * (target.xyz[axis] - origin.xyz[axis]);
            }
            s.gain = origin.gain + t * (target.gain - origin.gain);
            s.size = origin.size + t * (target.size - origin.size);
            return s;
        };
        // The reference DAMF path samples gain and size changes every 64
        // samples and at the endpoint. Pure position moves use one ramp.
        const bool stepped = change.ramp && (origin.gain != target.gain || origin.size != target.size);
        const auto s = interpolate(stepped ? sample : until);
        const auto ramp = stepped ? 0 : std::min(end, until) - change.start;
        out << "  - ID: " << first_object_id(bed) + slot << "\n    samplePos: " << sample
            << "\n    active: " << (s.active ? "true" : "false")
            << "\n    pos: [" << s.xyz[0] << ", " << s.xyz[1] << ", " << s.xyz[2] << "]"
            << "\n    snap: " << (s.snap ? "true" : "false")
            << "\n    elevation: " << (s.elevation ? "true" : "false")
            << "\n    zones: " << zone_name(s.zone) << "\n    size: " << s.size
            << "\n    decorr: 0\n    importance: " << s.importance << "\n    gain: ";
        if (s.active && s.gain > 0) { out << 20.0 * std::log10(s.gain); }
        else { out << "-inf"; }
        out << "\n    rampLength: " << ramp
            << "\n    trimBypass: " << (s.bypass ? "true" : "false")
            << "\n    dialog: -1\n    music: -1\n    screenFactor: 0\n    depthFactor: 0.25\n"
            << "    headTrackMode: undefined\n    binauralRenderMode: " << mode_name(object.mode) << '\n';
        ++rows;
        const auto last = std::min(end, until - 1);
        if (stepped && sample < last) {
            cursor.sample = std::min(sample + 64, last);
        } else {
            cursor.origin = interpolate(until);
            cursor.sample = until;
            ++cursor.index;
        }
    }
    return rows;
}

}  // namespace dekophony::atmos
