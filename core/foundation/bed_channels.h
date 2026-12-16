#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "dekophony/object_audio.h"

// Fixed input positions shared by the object consumers. Output bed layouts
// have their own speaker labels and do not define these coordinates.
namespace dekophony::bed {

using audio::BedChannel;

constexpr std::uint32_t bit(BedChannel channel) {
    return 1u << static_cast<unsigned>(channel);
}

// 每个 bed 声道的固定方位：speakerLabel 各自对应唯一的 ADM (X,Y,Z)，与目标扬声器
// 布局无关。天空声道的 X 取墙边（±1）：点声源的横向声像只在扬声器跨度的端点之间分摊，
// 取端点仍落在输出布局顶部声道的满功率区里，与顶部声道互相下混的结果一致。Lw/Rw 的 Y
// 记作 0,677419，即 42/62 = 21/31。LFE/LFE2 不参与摆位，位置记为原点。
struct ChannelSpec {
    BedChannel channel;
    const char* short_name;
    const char* label;
    double xyz[3];
};

inline constexpr ChannelSpec kChannels[] = {
    {BedChannel::kLeft, "L", "RC_L", {-1.0, 1.0, 0.0}},
    {BedChannel::kRight, "R", "RC_R", {1.0, 1.0, 0.0}},
    {BedChannel::kCenter, "C", "RC_C", {0.0, 1.0, 0.0}},
    {BedChannel::kLfe, "LFE", "RC_LFE", {0.0, 0.0, 0.0}},
    {BedChannel::kLeftSurround, "Ls", "RC_LS", {-1.0, 0.0, 0.0}},
    {BedChannel::kRightSurround, "Rs", "RC_RS", {1.0, 0.0, 0.0}},
    {BedChannel::kLeftRearSurround, "Lrs", "RC_LB", {-1.0, -1.0, 0.0}},
    {BedChannel::kRightRearSurround, "Rrs", "RC_RB", {1.0, -1.0, 0.0}},
    {BedChannel::kTopFrontLeft, "Ltf", "RC_TFL", {-1.0, 1.0, 1.0}},
    {BedChannel::kTopFrontRight, "Rtf", "RC_TFR", {1.0, 1.0, 1.0}},
    {BedChannel::kTopSideLeft, "Ltm", "RC_TSL", {-1.0, 0.0, 1.0}},
    {BedChannel::kTopSideRight, "Rtm", "RC_TSR", {1.0, 0.0, 1.0}},
    {BedChannel::kTopBackLeft, "Ltr", "RC_TBL", {-1.0, -1.0, 1.0}},
    {BedChannel::kTopBackRight, "Rtr", "RC_TBR", {1.0, -1.0, 1.0}},
    {BedChannel::kLeftWide, "Lw", "RC_LW", {-1.0, 21.0 / 31.0, 0.0}},
    {BedChannel::kRightWide, "Rw", "RC_RW", {1.0, 21.0 / 31.0, 0.0}},
    {BedChannel::kLfe2, "LFE2", "RC_LFE2", {0.0, 0.0, 0.0}},
};

inline const ChannelSpec* spec_of(BedChannel channel) {
    for (const ChannelSpec& spec : kChannels) {
        if (spec.channel == channel) {
            return &spec;
        }
    }
    return nullptr;
}

inline bool bed_channel_adm_position(BedChannel channel, double xyz[3]) {
    const ChannelSpec* spec = spec_of(channel);
    if (spec == nullptr || xyz == nullptr) {
        return false;
    }
    std::memcpy(xyz, spec->xyz, sizeof(spec->xyz));
    return true;
}

inline std::uint32_t channel_mask(const audio::ProgramState& program) {
    std::uint32_t mask = 0;
    for (BedChannel label : program.bed_labels) {
        if (label < BedChannel::kCount) { mask |= bit(label); }
    }
    return mask;
}

inline std::vector<BedChannel> object_channels(std::uint32_t mask) {
    std::vector<BedChannel> channels;
    for (const ChannelSpec& spec : kChannels) {
        const BedChannel channel = spec.channel;
        if ((mask & bit(channel)) == 0u) {
            continue;
        }
        if (channel == BedChannel::kLfe || channel == BedChannel::kLfe2) {
            continue;
        }
        channels.push_back(channel);
    }
    return channels;
}

}  // namespace dekophony::bed
