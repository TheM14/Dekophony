#include "bed_routing.h"

#include <cmath>
#include <cstring>

#include "foundation/bed_channels.h"
#include "speaker_layouts.h"

namespace dekophony::dolby_equal_power {
namespace {

using audio::BedChannel;

// ETSI TS 103 420 Table B.10: the fixed ADM position of every Table 12 bed
// channel.  bed_output_description() matches these points against the target
// layout; the kChannels table in foundation/bed_channels.h keeps the ADM/binaural path's coordinates.
struct TableB10Position {
    BedChannel channel;
    double xyz[3];
};

constexpr TableB10Position kTableB10[kBedLabelCount] = {
    {BedChannel::kLeft, {-1.0, 1.0, 0.0}},
    {BedChannel::kRight, {1.0, 1.0, 0.0}},
    {BedChannel::kCenter, {0.0, 1.0, 0.0}},
    {BedChannel::kLfe, {-1.0, 1.0, -1.0}},
    {BedChannel::kLeftSurround, {-1.0, 0.0, 0.0}},
    {BedChannel::kRightSurround, {1.0, 0.0, 0.0}},
    {BedChannel::kLeftRearSurround, {-1.0, -1.0, 0.0}},
    {BedChannel::kRightRearSurround, {1.0, -1.0, 0.0}},
    {BedChannel::kTopFrontLeft, {-1.0, 1.0, 1.0}},
    {BedChannel::kTopFrontRight, {1.0, 1.0, 1.0}},
    {BedChannel::kTopSideLeft, {-1.0, 0.0, 1.0}},
    {BedChannel::kTopSideRight, {1.0, 0.0, 1.0}},
    {BedChannel::kTopBackLeft, {-1.0, -1.0, 1.0}},
    {BedChannel::kTopBackRight, {1.0, -1.0, 1.0}},
    {BedChannel::kLeftWide, {-1.0, 21.0 / 31.0, 0.0}},
    {BedChannel::kRightWide, {1.0, 21.0 / 31.0, 0.0}},
    {BedChannel::kLfe2, {1.0, 1.0, -1.0}},
};

// bed_layout.BED_REFERENCE_POSITIONS_Q15; index 3 is the non-spatial sentinel.
constexpr std::int32_t kReferencePositions[kBedReferencePositionCount][3] = {
    {0, 0, 0},          {32767, 0, 0},      {16384, 0, 0},      {-1, -1, -1},
    {0, 16384, 0},      {32767, 16384, 0},  {0, 32767, 0},      {32767, 32767, 0},
    {16384, 32767, 0},  {5285, 0, 0},       {27483, 0, 0},      {0, 5285, 0},
    {32767, 5285, 0},   {7928, 0, 32767},   {24840, 0, 32767},  {7928, 7928, 32767},
    {24840, 7928, 32767}, {7928, 16384, 32767}, {24840, 16384, 32767},
    {7928, 24840, 32767}, {24840, 24840, 32767}, {7928, 32767, 32767},
    {24840, 32767, 32767}, {11099, 0, 0},    {21669, 0, 0},      {0, 11099, 0},
    {32767, 11099, 0},  {0, 21669, 0},      {32767, 21669, 0},  {0, 27483, 0},
    {32767, 27483, 0},  {5285, 32767, 0},   {27483, 32767, 0},  {11099, 32767, 0},
    {21669, 32767, 0},  {16384, 0, 32767},  {16384, 16384, 32767},
    {16384, 32767, 32767},
};

// 自动 trim 的每个布局基准衰减，单位 dB。
struct AttenuationEntry {
    const char* compact_name;
    double db;
};

constexpr AttenuationEntry kAttenuation[] = {
    {"20", -4.5},  {"31", -4.5},  {"40", -3.0},  {"51", -3.0},
    {"60", -1.5},  {"71", -1.5},  {"512", -2.25}, {"514", -1.5},
    {"712", -0.75}, {"714", 0.0}, {"914", 0.0},  {"916", 0.0},
};

constexpr int kMaxChannels = static_cast<int>(ejoc::speaker_tables::kMaxChannels);

void set_sentinel(std::int32_t coordinate[3]) {
    coordinate[0] = -1;
    coordinate[1] = -1;
    coordinate[2] = -1;
}

bool is_sentinel(const std::int32_t coordinate[3]) {
    return coordinate[0] == -1 && coordinate[1] == -1 && coordinate[2] == -1;
}

bool is_lfe_label(BedChannel channel) {
    return channel == BedChannel::kLfe || channel == BedChannel::kLfe2;
}

const TableB10Position* table_b10(BedChannel channel) {
    for (const TableB10Position& entry : kTableB10) {
        if (entry.channel == channel) {
            return &entry;
        }
    }
    return nullptr;
}

// ADM 笛卡尔坐标 -> 渲染器方位 (u 右, v 后, w 上)。
void render_coordinates(const double xyz[3], double out[3]) {
    out[0] = (xyz[0] + 1.0) * 0.5;
    out[1] = (1.0 - xyz[1]) * 0.5;
    out[2] = xyz[2];
}

// 渲染器方位的欧氏距离，比较的是归一化到 0..1 的坐标。
double render_distance(const double left[3], const double right[3]) {
    const double du = left[0] - right[0];
    const double dv = left[1] - right[1];
    const double dw = left[2] - right[2];
    return std::sqrt(du * du + dv * dv + dw * dw);
}

// Reference-position matching: the non-spatial sentinel resolves to index 3.
int nearest_reference(const std::int32_t coordinate[3]) {
    if (is_sentinel(coordinate)) {
        return 3;
    }
    const double position[3] = {
        static_cast<double>(coordinate[0]) / 32768.0,
        static_cast<double>(coordinate[1]) / 32768.0,
        static_cast<double>(coordinate[2]) / 32768.0,
    };
    int best = 3;
    double best_distance = 0.0;
    bool have_best = false;
    for (int index = 0; index < kBedReferencePositionCount; ++index) {
        const std::int32_t* candidate = kReferencePositions[index];
        if (candidate[0] == -1 && candidate[1] == -1 && candidate[2] == -1) {
            continue;
        }
        const double point[3] = {
            static_cast<double>(candidate[0]) / 32768.0,
            static_cast<double>(candidate[1]) / 32768.0,
            static_cast<double>(candidate[2]) / 32768.0,
        };
        const double distance = render_distance(position, point);
        if (!have_best || distance < best_distance) {
            best = index;
            best_distance = distance;
            have_best = true;
        }
    }
    return best;
}

// 目标布局里离 desired 最近、且在 0.05 容差内的输出声道；没有返回 -1。
int nearest_channel(const double desired[3], const std::int32_t positions[][3],
                    std::uint32_t channel_count) {
    int best = -1;
    double best_distance = 0.0;
    bool have_best = false;
    for (std::uint32_t index = 0; index < channel_count; ++index) {
        if (is_sentinel(positions[index])) {
            continue;
        }
        const double point[3] = {
            static_cast<double>(positions[index][0]) / 32768.0,
            static_cast<double>(positions[index][1]) / 32768.0,
            static_cast<double>(positions[index][2]) / 32768.0,
        };
        const double distance = render_distance(desired, point);
        if (!have_best || distance < best_distance) {
            best = static_cast<int>(index);
            best_distance = distance;
            have_best = true;
        }
    }
    if (have_best && best_distance <= 0.05) {
        return best;
    }
    return -1;
}

// 输出声道 index -> 该声道的 Q15 方位；LFE 与非空间声道给 sentinel。
void channel_positions(const LayoutInfo& layout,
                       std::int32_t positions[][3]) {
    for (int index = 0; index < kMaxChannels; ++index) {
        set_sentinel(positions[index]);
    }
    const auto* geometry = ejoc::speaker_tables::find_layout(layout.speaker_bitfield);
    if (geometry != nullptr) {
        bool known[kMaxChannels] = {};
        std::int32_t found[kMaxChannels][3];
        for (int index = 0; index < kMaxChannels; ++index) {
            set_sentinel(found[index]);
        }
        for (const auto& region : geometry->regions) {
            for (std::size_t point = 0; point < region.point_count; ++point) {
                const auto speaker = static_cast<int>(region.points[point].speaker_id);
                if (speaker < 0 || speaker >= kMaxChannels || known[speaker]) {
                    continue;
                }
                for (int axis = 0; axis < 3; ++axis) {
                    found[speaker][axis] =
                        static_cast<std::int32_t>(region.points[point].coordinate_q15[axis]);
                }
                known[speaker] = true;
            }
        }
        const std::uint32_t count =
            layout.channel_count < static_cast<std::uint32_t>(kMaxChannels)
                ? layout.channel_count
                : static_cast<std::uint32_t>(kMaxChannels);
        for (std::uint32_t index = 0; index < count; ++index) {
            const char* name = layout.channel_names != nullptr ? layout.channel_names[index]
                                                               : nullptr;
            if (name != nullptr && std::strcmp(name, "LFE") == 0) {
                continue;
            }
            if (known[index]) {
                for (int axis = 0; axis < 3; ++axis) {
                    positions[index][axis] = found[index][axis];
                }
            }
        }
    }
}

int channel_index(const LayoutInfo& layout, const char* name) {
    if (name == nullptr || layout.channel_names == nullptr) {
        return -1;
    }
    for (std::uint32_t index = 0; index < layout.channel_count; ++index) {
        if (std::strcmp(layout.channel_names[index], name) == 0) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

double attenuation_db(const LayoutInfo& layout) {
    for (const AttenuationEntry& entry : kAttenuation) {
        if (std::strcmp(entry.compact_name, layout.compact_name) == 0) {
            return entry.db;
        }
    }
    return 0.0;
}

}  // namespace

const std::int32_t (*bed_reference_positions_q15())[3] {
    return kReferencePositions;
}

BedOutputDescription bed_output_description(const LayoutInfo& layout) {
    BedOutputDescription description;
    std::int32_t positions[kMaxChannels][3];
    channel_positions(layout, positions);
    const std::uint32_t output_count =
        layout.channel_count < static_cast<std::uint32_t>(kMaxChannels)
            ? layout.channel_count
            : static_cast<std::uint32_t>(kMaxChannels);
    description.output_labels.reserve(output_count);
    for (std::uint32_t index = 0; index < output_count; ++index) {
        description.output_labels.push_back(nearest_reference(positions[index]));
    }
    for (int label = 0; label < kBedLabelCount; ++label) {
        const BedChannel channel = static_cast<BedChannel>(label);
        const auto* spec = bed::spec_of(channel);
        const char* name = spec && channel != BedChannel::kLfe2 ? spec->short_name : nullptr;
        int slot = -1;
        if (name != nullptr && name[0] != '\0') {
            slot = channel_index(layout, name);
        }
        if (slot < 0 && channel == BedChannel::kLfe2) {
            slot = channel_index(layout, "LFE");
        }
        const TableB10Position* position = table_b10(channel);
        double desired[3] = {0.0, 0.0, 0.0};
        if (position != nullptr) {
            render_coordinates(position->xyz, desired);
        }
        if (slot < 0 && position != nullptr) {
            slot = nearest_channel(desired, positions, output_count);
        }
        if (slot < 0) {
            description.label_to_slot[label] = is_lfe_label(channel) ? -1 : -2;
        } else {
            description.label_to_slot[label] = slot;
        }
        if (is_lfe_label(channel)) {
            description.direct_output_labels[label] = 3;
        } else {
            int best = 3;
            double best_distance = 0.0;
            bool have_best = false;
            for (int index = 0; index < kBedReferencePositionCount; ++index) {
                const std::int32_t* candidate = kReferencePositions[index];
                if (candidate[0] == -1 && candidate[1] == -1 && candidate[2] == -1) {
                    continue;
                }
                const double point[3] = {
                    static_cast<double>(candidate[0]) / 32768.0,
                    static_cast<double>(candidate[1]) / 32768.0,
                    static_cast<double>(candidate[2]) / 32768.0,
                };
                const double distance = render_distance(desired, point);
                if (!have_best || distance < best_distance) {
                    best = index;
                    best_distance = distance;
                    have_best = true;
                }
            }
            description.direct_output_labels[label] = best;
        }
    }
    description.automatic_attenuation_db = attenuation_db(layout);
    return description;
}

}  // namespace dekophony::dolby_equal_power
