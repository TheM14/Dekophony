#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "dekophony/atmos_master_exporter.h"

namespace dekophony::atmos {

// Dolby Atmos Master ADM Profile, Table 2-1. Conversion Tool also enforces
// the 118-object limit for DAMF, even with a smaller bed.
inline constexpr std::uint32_t kMaxObjects = 118;
inline constexpr std::uint32_t kMaxTracks = 128;

// Output tracks only. An input bed can itself be reconstructed as fixed objects.
struct Channel {
    const char* label;  // DAMF name, ADM uses RC_ + label
    const char* adm_name;
    double xyz[3];
};

// Dolby Atmos Master ADM Profile, Table 10. A 5.1 surround is not a
// 7.1 side surround with the rear pair removed.
inline constexpr Channel kChannels[] = {
    {"L",   "RoomCentricLeft",              {-1,  1,  0}},
    {"R",   "RoomCentricRight",             { 1,  1,  0}},
    {"C",   "RoomCentricCenter",            { 0,  1,  0}},
    {"LFE", "RoomCentricLFE",               {-1,  1, -1}},
    {"Lss", "RoomCentricLeftSideSurround",  {-1,  0,  0}},
    {"Rss", "RoomCentricRightSideSurround", { 1,  0,  0}},
    {"Lrs", "RoomCentricLeftRearSurround",  {-1, -1,  0}},
    {"Rrs", "RoomCentricRightRearSurround", { 1, -1,  0}},
    {"Lts", "RoomCentricLeftTopSurround",   {-1,  0,  1}},
    {"Rts", "RoomCentricRightTopSurround",  { 1,  0,  1}},
    {"Ls",  "RoomCentricLeftSurround",      {-1, -0.36397, 0}},
    {"Rs",  "RoomCentricRightSurround",     { 1, -0.36397, 0}},
};

struct BedLayout {
    const char* name;
    std::uint32_t count;
    std::uint32_t lfe;  // zero-based interleaved track
    std::uint32_t channels[10];  // indices into kChannels in file order

    constexpr const Channel& operator[](std::uint32_t i) const { return kChannels[channels[i]]; }
    constexpr std::uint32_t object_track(std::uint32_t slot) const { return count + slot; }

    // Silent bed tracks may receive audio in an editor. Only LFE stays Off.
    constexpr BinauralMode binaural_mode(std::uint32_t track, BinauralMode mode) const {
        return track == lfe ? BinauralMode::Off : mode;
    }
};

struct MasterLayout {
    struct ObjectTrack {
        std::uint32_t source;
        BinauralMode mode;
    };
    struct Route {
        std::int64_t start;
        std::uint32_t track;  // output object index, excluding the bed
    };

    BedLayout bed;
    std::vector<ObjectTrack> objects;
    std::vector<std::vector<Route>> routes;  // per input plane, starting at sample zero
    bool has_object_modes = false;

    std::uint32_t tracks() const { return bed.count + static_cast<std::uint32_t>(objects.size()); }
};

inline constexpr BedLayout kBed01{"0.1", 1, 0, {3}};
inline constexpr BedLayout kBed51{"5.1", 6, 3, {0, 1, 2, 3, 10, 11}};
inline constexpr BedLayout kBed71{"7.1", 8, 3, {0, 1, 2, 3, 4, 5, 6, 7}};
inline constexpr BedLayout kBed712{"7.1.2", 10, 3, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}};

inline const BedLayout* resolve_bed(const Options& options) {
    if (!options.bed_layout) { return options.format == Format::Damf ? &kBed01 : &kBed51; }
    const std::string_view requested(*options.bed_layout);
    if (options.format == Format::Damf && requested == kBed01.name) { return &kBed01; }
    if (requested == kBed51.name) { return &kBed51; }
    if (requested == kBed71.name) { return &kBed71; }
    if (requested == kBed712.name) { return &kBed712; }
    return nullptr;
}

}  // namespace dekophony::atmos
