#include "joc_rebuilder/bitstream/bed_layout.h"

#include <cmath>

#include "foundation/bed_channels.h"

namespace joc::joc {
namespace {

using bed::bit;

// Table 12 每个 bit 展开的声道（LSB 在前）。
struct StandardBit {
    BedChannel first;
    BedChannel second;  // kCount 表示单声道
};

constexpr StandardBit kStandardBits[10] = {
    {BedChannel::kLeft, BedChannel::kRight},
    {BedChannel::kCenter, BedChannel::kCount},
    {BedChannel::kLfe, BedChannel::kCount},
    {BedChannel::kLeftSurround, BedChannel::kRightSurround},
    {BedChannel::kLeftRearSurround, BedChannel::kRightRearSurround},
    {BedChannel::kTopFrontLeft, BedChannel::kTopFrontRight},
    {BedChannel::kTopSideLeft, BedChannel::kTopSideRight},
    {BedChannel::kTopBackLeft, BedChannel::kTopBackRight},
    {BedChannel::kLeftWide, BedChannel::kRightWide},
    {BedChannel::kLfe2, BedChannel::kCount},
};

// Table 13 的 17 bit 非标准掩码（LSB 在前）。
constexpr BedChannel kNonStandardBits[17] = {
    BedChannel::kLfe2, BedChannel::kRightWide, BedChannel::kLeftWide,
    BedChannel::kTopBackRight, BedChannel::kTopBackLeft,
    BedChannel::kTopSideRight, BedChannel::kTopSideLeft,
    BedChannel::kTopFrontRight, BedChannel::kTopFrontLeft,
    BedChannel::kRightRearSurround, BedChannel::kLeftRearSurround,
    BedChannel::kRightSurround, BedChannel::kLeftSurround,
    BedChannel::kLfe, BedChannel::kCenter, BedChannel::kRight,
    BedChannel::kLeft,
};

// 标准 bed 布局名，键是声明声道的集合。
struct LayoutName {
    std::uint32_t mask;
    const char* name;
};

constexpr std::uint32_t mask_of() { return 0u; }

constexpr LayoutName kLayoutNames[] = {
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight), "2.0"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) | bit(BedChannel::kCenter), "3.0"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) | bit(BedChannel::kCenter) |
         bit(BedChannel::kLfe), "3.1"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround), "4.0"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter), "5.0"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe), "5.1"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround), "6.0"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround), "7.1"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kLeftWide) | bit(BedChannel::kRightWide), "9.1"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kTopSideLeft) | bit(BedChannel::kTopSideRight), "5.1.2"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kTopFrontLeft) | bit(BedChannel::kTopFrontRight) |
         bit(BedChannel::kTopBackLeft) | bit(BedChannel::kTopBackRight), "5.1.4"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kTopSideLeft) | bit(BedChannel::kTopSideRight), "7.1.2"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kTopFrontLeft) | bit(BedChannel::kTopFrontRight) |
         bit(BedChannel::kTopBackLeft) | bit(BedChannel::kTopBackRight), "7.1.4"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kTopFrontLeft) | bit(BedChannel::kTopFrontRight) |
         bit(BedChannel::kTopSideLeft) | bit(BedChannel::kTopSideRight) |
         bit(BedChannel::kTopBackLeft) | bit(BedChannel::kTopBackRight), "7.1.6"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kLeftWide) | bit(BedChannel::kRightWide) |
         bit(BedChannel::kTopSideLeft) | bit(BedChannel::kTopSideRight), "9.1.2"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kLeftWide) | bit(BedChannel::kRightWide) |
         bit(BedChannel::kTopFrontLeft) | bit(BedChannel::kTopFrontRight) |
         bit(BedChannel::kTopBackLeft) | bit(BedChannel::kTopBackRight), "9.1.4"},
    {bit(BedChannel::kLeft) | bit(BedChannel::kRight) |
         bit(BedChannel::kLeftSurround) | bit(BedChannel::kRightSurround) |
         bit(BedChannel::kCenter) | bit(BedChannel::kLfe) |
         bit(BedChannel::kLeftRearSurround) | bit(BedChannel::kRightRearSurround) |
         bit(BedChannel::kLeftWide) | bit(BedChannel::kRightWide) |
         bit(BedChannel::kTopFrontLeft) | bit(BedChannel::kTopFrontRight) |
         bit(BedChannel::kTopSideLeft) | bit(BedChannel::kTopSideRight) |
         bit(BedChannel::kTopBackLeft) | bit(BedChannel::kTopBackRight), "9.1.6"},
};

const char* layout_name_for(std::uint32_t mask) {
    for (const LayoutName& entry : kLayoutNames) {
        if (entry.mask == mask) {
            return entry.name;
        }
    }
    return "";
}

BedLayout from_mask(std::uint32_t mask, bool bed_only, bool complete) {
    BedLayout layout;
    layout.bed_only = bed_only;
    layout.complete = complete;
    if (mask == 0u) {
        return layout;
    }
    layout.present = true;
    layout.mask = mask;
    layout.name = layout_name_for(mask);
    layout.channels = bed::object_channels(mask);
    return layout;
}

}  // namespace

BedLayout resolve_bed_layout(const std::vector<oamd::BedAssignment>& assignments,
                             bool bed_only) {
    bool complete = true;
    std::uint32_t mask = 0;
    for (const oamd::BedAssignment& assignment : assignments) {
        if (assignment.lfe_only) {
            mask |= bit(BedChannel::kLfe);
            complete = false;
            continue;
        }
        if (assignment.standard) {
            for (int index = 0; index < 10; ++index) {
                if (((assignment.mask >> index) & 1u) == 0u) {
                    continue;
                }
                mask |= bit(kStandardBits[index].first);
                if (kStandardBits[index].second != BedChannel::kCount) {
                    mask |= bit(kStandardBits[index].second);
                }
            }
            continue;
        }
        for (int index = 0; index < 17; ++index) {
            if (((assignment.mask >> index) & 1u) != 0u) {
                mask |= bit(kNonStandardBits[index]);
            }
        }
        complete = false;  // 非标准掩码的声道名不在本标准表里
    }
    return from_mask(mask, bed_only, complete);
}

const char* bed_channel_short_name(BedChannel channel) {
    const auto* spec = bed::spec_of(channel);
    return spec != nullptr ? spec->short_name : "";
}

const char* bed_channel_label(BedChannel channel) {
    const auto* spec = bed::spec_of(channel);
    return spec != nullptr ? spec->label : "";
}

bool bed_channel_adm_position(BedChannel channel, double xyz[3]) {
    return bed::bed_channel_adm_position(channel, xyz);
}

bool bed_channel_q15(BedChannel channel, std::uint16_t q15[3]) {
    double xyz[3] = {0.0, 0.0, 0.0};
    if (!bed_channel_adm_position(channel, xyz) || q15 == nullptr) {
        return false;
    }
    // Q15 满刻度是 32768（渲染器按 q / 32768 还原方位），所以用 32768 定标并四舍五入；
    // 截断会让半格位置（16384、7928）各低 1。
    const double q1 = (xyz[0] + 1.0) * 0.5 * 32768.0;
    const double q2 = (1.0 - xyz[1]) * 0.5 * 32768.0;
    const double q3 = xyz[2] * 32768.0;
    const double rounded[3] = {q1 + 0.5, q2 + 0.5, q3 + 0.5};
    for (int axis = 0; axis < 3; ++axis) {
        const double value = rounded[axis] < 0.0
                                 ? 0.0
                                 : (rounded[axis] > 32767.0 ? 32767.0 : rounded[axis]);
        q15[axis] = static_cast<std::uint16_t>(value);
    }
    return true;
}

BedLayout scene_bed_layout(const audio::ProgramState& program) {
    const auto mask = bed::channel_mask(program);
    const bool bed_only = program.content_bed && !program.content_isf && !program.content_dynamic;
    return from_mask(mask, bed_only, false);
}

}  // namespace joc::joc
