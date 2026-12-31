#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "dekophony/core_pcm.h"

namespace dekophony::audio {

inline constexpr int kMaxSlots = 16;  // legacy trim flag storage
inline constexpr int kTrimConfigs = 9;

// OAMD Table 12 的标准 bed 声道。LSB 顺序与声明顺序一致：L/R、C、LFE、
// Ls/Rs、Lrs/Rrs、TFL/TFR、TSL/TSR、TBL/TBR、LW/RW、LFE2。
// The enum values are the reference's BED_LABEL_INDEX - 1.
enum class BedChannel : std::uint8_t {
    kLeft = 0,
    kRight,
    kCenter,
    kLfe,
    kLeftSurround,
    kRightSurround,
    kLeftRearSurround,
    kRightRearSurround,
    kTopFrontLeft,
    kTopFrontRight,
    kTopSideLeft,
    kTopSideRight,
    kTopBackLeft,
    kTopBackRight,
    kLeftWide,
    kRightWide,
    kLfe2,
    kCount,
};

// One of the nine per-configuration trim records of the OAMD trim element.
// ``kAbsent`` means the configuration carries no data (the element only
// carries explicit records when global_trim_mode is 2).
enum class TrimConfigKind : std::uint8_t {
    kAbsent = 0,
    kDefault,
    kDisabled,
    kExplicit,
};

struct TrimConfig {
    TrimConfigKind kind = TrimConfigKind::kAbsent;
    std::uint8_t presence = 0;  // b_*_trim_present bits of an explicit record
    double centre = 0.0;        // dB
    double surround = 0.0;      // dB
    double height = 0.0;        // dB
    double balance_overhead = 0.0;  // bal3d_y_tb, [-1, 1]
    double balance_listener = 0.0;  // bal3d_y_lis, [-1, 1]
};

// Programme calibration carried by the OAMD trim element: warp mode, global
// trim mode, the nine configuration records and the per-object bypass flags.
struct ProgramTrim {
    std::uint32_t warp_mode = 0;
    std::uint32_t global_trim_mode = 0;
    TrimConfig configs[kTrimConfigs];
    std::uint32_t object_count = 0;
    bool disable_per_object[kMaxSlots] = {};
};

// OAMD object kind: the programme assigns objects to the bed, to an ISF
// configuration, or to the dynamic (positional) set, in that order.
enum class ObjectKind : std::uint8_t {
    kBed = 0,
    kIsf = 1,
    kDynamic = 2,
};

// Resolved headphone command, not the AC-4 common operation mode.
enum class BinauralMode : std::uint8_t { Off = 0, Near = 1, Far = 2, Mid = 3 };

// Render state of one object in one block (5.5.9 object_info_block).
struct ObjectRenderState {
    bool not_active = false;
    std::int32_t gain_q = 4096;      // integer gain, unity = 4096
    std::int32_t priority_q = 32767;
    std::int32_t qx = 16384;          // Q15 room position, 0..32767
    std::int32_t qy = 0;          // Q15 room position, 0..32767
    std::int32_t qz = 0;          // signed Q15 elevation
    std::uint8_t zone_idx = 0;
    bool enable_elevation = true;
    std::uint8_t size_mode = 0;   // 0 none, 1 isotropic, 2 per-axis
    std::uint16_t size_q[3] = {0, 0, 0};  // Q15 size per axis
    bool snap = false;
    std::uint16_t divergence_q = 0;  // Q15 divergence width
    // Absent holds this object's previous mode, initially the renderer default.
    std::optional<BinauralMode> binaural_mode = std::nullopt;
};

struct ObjectBlockState {
    ObjectRenderState render;
};

// One object of the frame: its kind and the state of every block.
struct ObjectElementState {
    ObjectKind kind = ObjectKind::kDynamic;
    std::vector<ObjectBlockState> blocks;
};

// Timing shared by every object of one block. ``block_offset_samples`` already
// includes the element's sample_offset, like the reference block dictionary.
struct BlockTiming {
    std::uint32_t block_offset_samples = 0;
    std::uint32_t ramp_duration_samples = 0;
};

// Program assignment (5.5.3) as consumed by the speaker renderer.
struct ProgramState {
    bool dynamic_object_only = false;
    bool lfe_present = false;
    bool b_bed_chan_distribute = false;
    // program_assignment() content_description flags.
    bool content_reserved = false;
    bool content_bed = false;
    bool content_isf = false;
    bool content_dynamic = false;
    std::uint32_t num_bed_objects = 0;
    std::uint32_t num_isf_objects = 0;
    std::int32_t num_dynamic_objects = -1;  // -1 when the frame declares none
    std::uint32_t bed_mask = 0;             // 17-bit non-standard bed mask
    std::int32_t isf_idx = -1;              // -1 when the frame declares none
    // Declared bed labels in channel order, including LFE/LFE2. Index i is the
    // label of object i for i < num_bed_objects.
    std::vector<BedChannel> bed_labels;
};

// One element whose parsed content ended past its declared size. The reference
// keeps parsing such elements and only records the difference.
struct ElementSizeMismatch {
    std::uint32_t element_ordinal = 0;
    std::uint32_t element_id = 0;
    std::uint32_t declared_size_bytes = 0;
    std::uint32_t declared_end_bit = 0;
    std::uint32_t parsed_end_bit = 0;
};

// Full frame state (frame_state() in the reference): per-object per-block
// render state plus programme assignment, timing and trim.
struct Scene {
    std::uint32_t object_count = 0;
    std::uint32_t block_count = 0;
    std::uint32_t sample_offset = 0;            // object_element sample offset
    std::uint32_t ramp_duration_samples = 0;    // block 0
    std::vector<BlockTiming> blocks;
    std::vector<ObjectElementState> objects;
    ProgramState program;
    bool has_trim = false;
    ProgramTrim trim;
    std::vector<ElementSizeMismatch> size_mismatch;
};

// Returns true when the OAMD declaration entry at `oamd_index` is an LFE/LFE2
// bed channel routed to PCM slot 0 rather than a positioned object slot 1..N.
inline bool is_lfe_bed_object(const Scene& frame, std::uint32_t oamd_index) {
    if (oamd_index >= frame.objects.size() ||
        frame.objects[oamd_index].kind != ObjectKind::kBed) {
        return false;
    }
    if (oamd_index < frame.program.bed_labels.size()) {
        const BedChannel channel = frame.program.bed_labels[oamd_index];
        return channel == BedChannel::kLfe ||
               channel == BedChannel::kLfe2;
    }
    return oamd_index == 0u && frame.program.dynamic_object_only &&
           frame.program.lfe_present;
}

// Maps 0-based non-LFE object slots (PCM slots 1..N) to OAMD declaration
// indices, skipping LFE/LFE2 bed entries in declaration order.
inline std::vector<std::uint32_t> object_indices(const Scene& frame) {
    std::vector<std::uint32_t> indices;
    indices.reserve(frame.objects.size());
    for (std::uint32_t index = 0; index < frame.objects.size(); ++index) {
        if (!is_lfe_bed_object(frame, index)) {
            indices.push_back(index);
        }
    }
    return indices;
}

// Read-only access for one synchronous call. The PCM and scene may have
// different owners. Both must outlive the view.
struct ObjectAudioFrameView {
    std::uint32_t sample_rate = kSampleRate;
    std::uint64_t pts_samples = 0;
    std::uint32_t frame_samples = kFrameSamples;
    std::uint32_t object_count = 0;
    std::int64_t outer_offset = 0;
    std::uint32_t object_delay_samples = 0;
    std::span<const float> pcm_planar;
    const Scene* metadata = nullptr;

    const float* plane(std::size_t index) const {
        return index <= object_count && frame_samples &&
                       pcm_planar.size() / frame_samples > index
                   ? pcm_planar.data() + index * frame_samples : nullptr;
    }

    bool valid() const {
        if (sample_rate != kSampleRate || !frame_samples ||
            pcm_planar.size() % frame_samples != 0 ||
            pcm_planar.size() / frame_samples != std::uint64_t{object_count} + 1) {
            return false;
        }
        if (!metadata) { return true; }
        const Scene& scene = *metadata;
        if (scene.blocks.size() != scene.block_count ||
            scene.objects.size() != scene.object_count) {
            return false;
        }
        for (const auto& object : scene.objects) {
            if (object.blocks.size() != scene.block_count) { return false; }
            for (const auto& block : object.blocks) {
                if (block.render.binaural_mode > BinauralMode::Mid) { return false; }
            }
        }
        return true;
    }
};

// Every plane owns frame_samples consecutive floats. Plane 0 is reserved for
// LFE. A missing scene continues the previous scene on the same sample clock.
struct ObjectAudioFrame {
    std::uint32_t sample_rate = kSampleRate;
    std::uint64_t pts_samples = 0;
    std::uint32_t frame_samples = kFrameSamples;
    std::uint32_t object_count = 0;
    std::int64_t outer_offset = 0;
    std::uint32_t object_delay_samples = 0;
    std::vector<float> pcm_planar;
    std::optional<Scene> metadata;

    ObjectAudioFrameView view() const & {
        return {sample_rate, pts_samples, frame_samples, object_count, outer_offset,
                object_delay_samples, pcm_planar, metadata ? &*metadata : nullptr};
    }
    ObjectAudioFrameView view() const && = delete;

    const float* plane(std::size_t index) const { return view().plane(index); }
    bool valid() const { return view().valid(); }
};

// Explicit ownership transfer by copy for consumers that need to retain data.
inline ObjectAudioFrame copy_frame(const ObjectAudioFrameView& view) {
    return {view.sample_rate, view.pts_samples, view.frame_samples, view.object_count,
            view.outer_offset, view.object_delay_samples,
            {view.pcm_planar.begin(), view.pcm_planar.end()},
            view.metadata ? std::optional<Scene>(*view.metadata) : std::nullopt};
}

}  // namespace dekophony::audio
