// Port of src/oamd_bits.py.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "foundation/status.h"
#include "joc_core.h"

#include "joc/object_audio.h"

namespace joc::joc {
using audio::BedChannel;
}  // namespace joc::joc

namespace joc::oamd {

using audio::kMaxSlots;
inline constexpr int kObjects = 15;
inline constexpr int kAxes = 3;
inline constexpr int kNQ12 = 62;
inline constexpr int kNQ3 = 15;
inline constexpr int kQ15Scale = 32768;
// Largest ISF configuration of Table 11b (5.6.0.11). A frame cannot carry more
// objects than this through any of the standard programmes, but the parser does
// not reject a larger count: it only bounds the legacy 16-slot view.
inline constexpr int kMaxObjects = 30;
inline constexpr int kMaxBlocks = 8;
inline constexpr std::uint32_t kTrimElementId = 2;
inline constexpr std::uint32_t kObjectElementId = 1;
inline constexpr std::uint32_t kExtendedElementId = 5;
using audio::kTrimConfigs;
inline constexpr int kBedLabelCount = 17;

using audio::TrimConfigKind;
using audio::TrimConfig;
using OamdTrim = audio::ProgramTrim;
using audio::ObjectKind;
using audio::ObjectRenderState;
using audio::ObjectBlockState;
using audio::ObjectElementState;
using audio::BlockTiming;
using audio::ProgramState;
using audio::ElementSizeMismatch;
using FrameState = audio::Scene;

// (the reference's None), i.e. hold the previous position.
struct SlotUpdate {
    std::int16_t q1 = -1;
    std::int16_t q2 = -1;
    std::int16_t q3 = -1;
};

struct OamdUpdate {
    SlotUpdate slots[kMaxSlots];
    std::uint32_t block_offset_samples = 0;
    std::uint32_t ramp_duration_samples = 0;
    std::uint32_t object_count = 0;
    bool dynamic_object_only = false;
    bool lfe_present = false;
    std::uint32_t num_bed_objects = 0;
    std::uint32_t num_isf_objects = 0;
    std::int32_t num_dynamic_objects = -1;
    // program_assignment() 的 content_description：bed / ISF / 动态对象三类内容。
    bool content_bed = false;
    bool content_isf = false;
    bool content_dynamic = false;
    // Trim element of this payload.  The element describes the programme, so
    // ``has_trim`` only marks the payloads that carry it; a payload without it
    // keeps whatever controls the caller already holds.
    OamdTrim trim;
    bool has_trim = false;
    // Full per-object per-block state of this payload. ``has_frame_state`` is
    // true whenever the parser produced it; the speaker metadata path and the
    // binaural position timeline consume it, while the legacy slot fields above
    // are kept for legacy callers.
    bool has_frame_state = false;
    FrameState frame_state;
};

class OamdState {
public:
    OamdState() { reset(); }

    void reset() {
        for (int slot = 0; slot < kMaxSlots; ++slot) {
            for (int axis = 0; axis < kAxes; ++axis) {
                q_[slot][axis] = 0;
            }
        }
        q_[0][0] = 16384;
        q_[0][1] = 16384;
    }

    void apply(const OamdUpdate& update) {
        for (int slot = 0; slot < kMaxSlots; ++slot) {
            const SlotUpdate& value = update.slots[slot];
            if (value.q1 >= 0) { q_[slot][0] = value.q1; }
            if (value.q2 >= 0) { q_[slot][1] = value.q2; }
            if (value.q3 >= 0) { q_[slot][2] = value.q3; }
        }
    }

    std::int16_t q(int slot, int axis) const { return q_[slot][axis]; }

    // Resolves one frame-state position block for one object.  The legacy
    // apply() entry above keeps the reference frame_update() view (16 slots,
    // block 0); the binaural position timeline uses this entry so a frame may
    // carry more objects and more blocks than that view can express.  Callers
    // skip inactive and non-dynamic objects themselves, exactly like the
    // reference's frame_update() value construction.
    void apply_render_state(int object_index, const ObjectRenderState& render) {
        if (object_index < 0 || object_index >= kMaxObjects) {
            return;
        }
        q_[object_index][0] = static_cast<std::int16_t>(render.qx);
        q_[object_index][1] = static_cast<std::int16_t>(render.qy);
        const std::int32_t elevation = render.enable_elevation ? render.qz : 0;
        q_[object_index][2] =
            static_cast<std::int16_t>(elevation > 0 ? elevation : 0);
    }

    // Objects 1..15 as q15 triples, the layout the speaker renderer consumes.
    void object_positions_q15(std::uint16_t out[kObjects][kAxes]) const {
        for (int object = 0; object < kObjects; ++object) {
            for (int axis = 0; axis < kAxes; ++axis) {
                out[object][axis] = static_cast<std::uint16_t>(q_[object + 1][axis]);
            }
        }
    }

private:
    std::int16_t q_[kMaxObjects][kAxes] = {};
};

using audio::is_lfe_bed_object;

inline std::vector<std::uint32_t> non_lfe_oamd_indices(const FrameState& frame) {
    auto indices = audio::object_indices(frame);
    // Old callers without a programme declaration supplied a leading LFE.
    const auto& p = frame.program;
    if (!p.dynamic_object_only && !p.content_bed && !p.content_isf && !p.content_dynamic &&
        p.bed_labels.empty() && !p.lfe_present && !indices.empty() && indices.front() == 0) {
        indices.erase(indices.begin());
    }
    return indices;
}

// Adapter for existing speaker, binaural and ADM entry points.
OamdUpdate make_update(FrameState state);

// q_of(k, n) = min(32767, floor(32768 k / n + 0.5)), the reference's quantiser.
int q_of(int k, int n);

struct BedAssignment {
    bool lfe_only = false;
    bool standard = false;
    std::uint32_t mask = 0;  // 10-bit standard or 17-bit non-standard mask
    // Declared channels in channel order; LFE is kept in place.
    std::vector<::joc::joc::BedChannel> channels;
};

struct ParseTrace {
    std::vector<BedAssignment> bed_assignments;
    std::uint32_t element_count = 0;
    std::uint32_t object_element_count = 0;
    std::uint32_t sample_offset_code = 0;
    std::uint32_t sample_offset = 0;
    std::uint32_t block_count = 0;
    std::uint32_t parsed_end_bit = 0;
    bool reserved_data_not_present = false;
};

// Legacy single-frame view (frame_update() in the reference): the 16-slot
// position update plus programme and trim.  A payload carrying more than 16
// objects or more than one position block is rejected, exactly like the
// reference legacy entry point.  The Rebuilder uses the full
// parse_id11_state() view for every output.
Status parse_id11(const std::uint8_t* payload, std::size_t payload_size, OamdUpdate* out);

// Full frame_state() view: per-object per-block state, no 16-slot or
// single-block restriction.  The legacy fields are filled as well whenever the
// frame fits them, so a caller can parse once and hand the same update to the
// renderers and to the ADM export path where its shape allows it.
Status parse_id11_state(const std::uint8_t* payload, std::size_t payload_size, OamdUpdate* out);

// Parses only the trim element of a payload.  ``out`` receives the first trim
// element found; ``*present`` is false when the payload carries none.  decode
// paths that need the OAMD calibration but no object state can use this
// without requiring an object element.
Status parse_trim(const std::uint8_t* payload, std::size_t payload_size, OamdTrim* out,
                  bool* present);

Status parse_id11_verbose(const std::uint8_t* payload, std::size_t payload_size, OamdUpdate* out,
                          ParseTrace* trace);

// Parses only the OAMD header and program_assignment(), which is all the
// cross-layer bed-mask check (spec section 11.2 item 2) needs.
Status parse_id11_bed_assignments(const std::uint8_t* payload, std::size_t payload_size,
                                  std::vector<BedAssignment>* out);

// 10-bit standard bed mask -> 17-bit non-standard bed mask (5.6.1.1.4).
std::uint32_t standard_bed_mask(std::uint32_t bed_mask);

}  // namespace joc::oamd
