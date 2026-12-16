#pragma once

#include <vector>

#include "dekophony/object_audio.h"
#include "speaker_layout_lookup.h"

namespace dekophony::dolby_equal_power {

inline constexpr int kBedLabelCount = static_cast<int>(audio::BedChannel::kCount);

// 参考位置网格 ``BED_REFERENCE_POSITIONS_Q15``：bed 标签与输出 slots 的最近邻
// 匹配都用这一组固定 Q15 点。索引 3 是 (-1,-1,-1)，表示 LFE 那样的非空间声源。
inline constexpr int kBedReferencePositionCount = 38;
const std::int32_t (*bed_reference_positions_q15())[3];

// 一个目标扬声器布局的 bed 路由描述（bed_layout.bed_output_description）：
// 按标准 bed 标签序（Table 12 的 17 个标签）给出目标 layout 的输出参考位置、
// 每个标签的输出 slot 与直连参考位置，以及该布局的自动 trim 基准衰减。
struct BedOutputDescription {
    std::vector<int> output_labels;  // 每个输出声道最近邻的参考位置索引
    int label_to_slot[kBedLabelCount] = {};  // -2 不可达，-1 LFE 通路
    int direct_output_labels[kBedLabelCount] = {};
    double automatic_attenuation_db = 0.0;
};

// 按几何表的内部 speaker_id 匹配 layout.channel_names。混音时再转成输出顺序。
BedOutputDescription bed_output_description(const LayoutInfo& layout);

}  // namespace dekophony::dolby_equal_power
