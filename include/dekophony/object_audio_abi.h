#pragma once

#include <new>
#include <stdexcept>

#include "dekophony/object_audio.h"
#include "dekophony_object_audio.h"

namespace dekophony::audio::abi {

static_assert(kMaxSlots == DEKOPHONY_TRIM_FLAGS && kTrimConfigs == DEKOPHONY_TRIM_CONFIGS);
static_assert(static_cast<int>(ObjectKind::kBed) == DEKOPHONY_OBJECT_BED &&
              static_cast<int>(ObjectKind::kIsf) == DEKOPHONY_OBJECT_ISF &&
              static_cast<int>(ObjectKind::kDynamic) == DEKOPHONY_OBJECT_DYNAMIC);
static_assert(static_cast<int>(BedChannel::kLfe) == DEKOPHONY_BED_LFE &&
              static_cast<int>(BedChannel::kLfe2) == DEKOPHONY_BED_LFE2);
static_assert(static_cast<int>(TrimConfigKind::kExplicit) == DEKOPHONY_TRIM_EXPLICIT);
static_assert(sizeof(dekophony_object_state) == 36 && offsetof(dekophony_object_state, snap) == 32);
static_assert(static_cast<int>(BinauralMode::Off) == DEKOPHONY_OBJECT_BINAURAL_OFF &&
              static_cast<int>(BinauralMode::Near) == DEKOPHONY_OBJECT_BINAURAL_NEAR &&
              static_cast<int>(BinauralMode::Far) == DEKOPHONY_OBJECT_BINAURAL_FAR &&
              static_cast<int>(BinauralMode::Mid) == DEKOPHONY_OBJECT_BINAURAL_MID);

namespace detail {

// Copy named fields in both directions. The native C++ types have their own
// padding, bools and enums. Never alias them as C structs across runtimes.
template<class D, class S>
void copy_state(D& dst, const S& src) {
    dst.not_active = src.not_active != 0;
    dst.gain_q = src.gain_q;
    dst.priority_q = src.priority_q;
    dst.qx = src.qx;
    dst.qy = src.qy;
    dst.qz = src.qz;
    dst.zone_idx = src.zone_idx;
    dst.enable_elevation = src.enable_elevation != 0;
    dst.size_mode = src.size_mode;
    for (int axis = 0; axis < 3; ++axis) { dst.size_q[axis] = src.size_q[axis]; }
    dst.snap = src.snap != 0;
    dst.divergence_q = src.divergence_q;
}

template<class D, class S>
void copy_assignment(D& dst, const S& src) {
    dst.dynamic_object_only = src.dynamic_object_only != 0;
    dst.lfe_present = src.lfe_present != 0;
    dst.b_bed_chan_distribute = src.b_bed_chan_distribute != 0;
    dst.content_reserved = src.content_reserved != 0;
    dst.content_bed = src.content_bed != 0;
    dst.content_isf = src.content_isf != 0;
    dst.content_dynamic = src.content_dynamic != 0;
    dst.num_bed_objects = src.num_bed_objects;
    dst.num_isf_objects = src.num_isf_objects;
    dst.num_dynamic_objects = src.num_dynamic_objects;
    dst.bed_mask = src.bed_mask;
    dst.isf_idx = src.isf_idx;
}

template<class D, class S>
void copy_trim(D& dst, const S& src) {
    dst.warp_mode = src.warp_mode;
    dst.global_trim_mode = src.global_trim_mode;
    dst.object_count = src.object_count;
    for (int i = 0; i < kTrimConfigs; ++i) {
        auto& out = dst.configs[i];
        const auto& in = src.configs[i];
        out.kind = static_cast<decltype(out.kind)>(in.kind);
        out.presence = in.presence;
        out.centre = in.centre;
        out.surround = in.surround;
        out.height = in.height;
        out.balance_overhead = in.balance_overhead;
        out.balance_listener = in.balance_listener;
    }
    for (int i = 0; i < kMaxSlots; ++i) {
        dst.disable_per_object[i] = src.disable_per_object[i] != 0;
    }
}

template<class D, class S>
void copy_scene_fields(D& dst, const S& src) {
    dst.object_count = src.object_count;
    dst.block_count = src.block_count;
    dst.sample_offset = src.sample_offset;
    dst.ramp_duration_samples = src.ramp_duration_samples;
}

template<class B, class M, class S>
void copy_records(B& blocks, M& mismatches, const S& src) {
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = src.blocks[i];
        blocks[i] = {b.block_offset_samples, b.ramp_duration_samples};
    }
    for (std::size_t i = 0; i < mismatches.size(); ++i) {
        const auto& m = src.size_mismatch[i];
        mismatches[i] = {m.element_ordinal, m.element_id, m.declared_size_bytes,
                         m.declared_end_bit, m.parsed_end_bit};
    }
}

}  // namespace detail

// One adapter per producer. A successful view borrows the input PCM and this
// adapter's reusable metadata storage until the next write or destruction.
class FrameWriter {
public:
    FrameWriter() = default;
    FrameWriter(const FrameWriter&) = delete;
    FrameWriter& operator=(const FrameWriter&) = delete;

    dekophony_error write(const ObjectAudioFrameView& frame, dekophony_object_frame& out) & noexcept try {
        out = {};
        if (!frame.valid()) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
        if (frame.metadata) {
            const auto& src = *frame.metadata;
            const auto count = std::uint64_t{src.object_count} * src.block_count;
            if (count > states_.max_size() || src.program.bed_labels.size() > UINT32_MAX ||
                src.size_mismatch.size() > UINT32_MAX) {
                return DEKOPHONY_ERR_INVALID_ARGUMENT;
            }
            write_scene(src, static_cast<std::size_t>(count));
        }
        dekophony_object_frame view{};
        dekophony_object_frame_init(&view);
        // Keep unextended frames consumable by existing v1 DLLs.
        if (!frame.metadata || !has_modes_) { view.abi_version = DEKOPHONY_OBJECT_AUDIO_ABI_V1; }
        view.sample_rate = frame.sample_rate;
        view.frame_samples = frame.frame_samples;
        view.pts_samples = frame.pts_samples;
        view.outer_offset = frame.outer_offset;
        view.object_delay_samples = frame.object_delay_samples;
        view.object_count = frame.object_count;
        view.pcm_count = frame.pcm_planar.size();
        view.pcm_planar = frame.pcm_planar.data();
        view.metadata = frame.metadata ? &scene_ : nullptr;
        const auto code = dekophony_object_frame_validate(&view);
        if (code == DEKOPHONY_OK) { out = view; }
        return static_cast<dekophony_error>(code);
    } catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
      catch (const std::length_error&) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
      catch (...) { return DEKOPHONY_ERR_INTERNAL; }

private:
    void write_scene(const Scene& src, std::size_t count) {
        detail::copy_scene_fields(scene_, src);
        blocks_.resize(src.block_count);
        mismatches_.resize(src.size_mismatch.size());
        detail::copy_records(blocks_, mismatches_, src);
        scene_.blocks = blocks_.data();
        scene_.mismatch_count = static_cast<std::uint32_t>(mismatches_.size());
        scene_.size_mismatch = mismatches_.data();

        kinds_.resize(src.object_count);
        states_.resize(count);
        has_modes_ = false;
        std::size_t slot = 0;
        for (std::size_t i = 0; i < kinds_.size(); ++i) {
            kinds_[i] = static_cast<std::uint8_t>(src.objects[i].kind);
            for (const auto& block : src.objects[i].blocks) {
                auto& state = states_[slot++];
                detail::copy_state(state, block.render);
                const auto mode = block.render.binaural_mode;
                state.has_binaural_mode = mode.has_value();
                state.binaural_mode = mode ? static_cast<std::uint8_t>(*mode) : 0;
                has_modes_ |= mode.has_value();
            }
        }
        scene_.object_kinds = kinds_.data();
        scene_.state_count = states_.size();
        scene_.states = states_.data();

        detail::copy_assignment(program_, src.program);
        labels_.resize(src.program.bed_labels.size());
        for (std::size_t i = 0; i < labels_.size(); ++i) {
            labels_[i] = static_cast<std::uint8_t>(src.program.bed_labels[i]);
        }
        program_.bed_label_count = static_cast<std::uint32_t>(labels_.size());
        program_.bed_labels = labels_.data();
        scene_.program = &program_;
        if (src.has_trim) { detail::copy_trim(trim_, src.trim); }
        scene_.trim = src.has_trim ? &trim_ : nullptr;
    }

    bool has_modes_ = false;
    dekophony_object_scene scene_{};
    dekophony_object_program program_{};
    dekophony_program_trim trim_{};
    std::vector<std::uint8_t> kinds_, labels_;
    std::vector<dekophony_object_timing> blocks_;
    std::vector<dekophony_object_state> states_;
    std::vector<dekophony_element_size_mismatch> mismatches_;
};

// One adapter per consumer. Do not retain the view past the C call. The
// receiver owns the converted scene, the producer still owns every sample.
class FrameReader {
public:
    FrameReader() = default;
    FrameReader(const FrameReader&) = delete;
    FrameReader& operator=(const FrameReader&) = delete;

    dekophony_error read(const dekophony_object_frame* frame, ObjectAudioFrameView& out) & noexcept try {
        out = {};
        const auto code = dekophony_object_frame_validate(frame);
        if (code != DEKOPHONY_OK) { return static_cast<dekophony_error>(code); }
        if (frame->metadata) {
            read_scene(*frame->metadata, frame->abi_version != DEKOPHONY_OBJECT_AUDIO_ABI_V1);
        }
        out = {frame->sample_rate, frame->pts_samples, frame->frame_samples, frame->object_count,
               frame->outer_offset, frame->object_delay_samples,
               {frame->pcm_planar, static_cast<std::size_t>(frame->pcm_count)},
               frame->metadata ? &scene_ : nullptr};
        return DEKOPHONY_OK;
    } catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
      catch (const std::length_error&) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
      catch (...) { return DEKOPHONY_ERR_INTERNAL; }

private:
    void read_scene(const dekophony_object_scene& src, bool supports_modes) {
        detail::copy_scene_fields(scene_, src);
        scene_.blocks.resize(src.block_count);
        scene_.size_mismatch.resize(src.mismatch_count);
        detail::copy_records(scene_.blocks, scene_.size_mismatch, src);

        scene_.objects.resize(src.object_count);
        std::size_t slot = 0;
        for (std::size_t i = 0; i < scene_.objects.size(); ++i) {
            auto& object = scene_.objects[i];
            object.kind = static_cast<ObjectKind>(src.object_kinds[i]);
            object.blocks.resize(src.block_count);
            for (auto& block : object.blocks) {
                const auto& state = src.states[slot++];
                detail::copy_state(block.render, state);
                block.render.binaural_mode.reset();
                if (supports_modes && state.has_binaural_mode) {
                    block.render.binaural_mode = static_cast<BinauralMode>(state.binaural_mode);
                }
            }
        }

        if (src.program) {
            detail::copy_assignment(scene_.program, *src.program);
            auto& labels = scene_.program.bed_labels;
            labels.resize(src.program->bed_label_count);
            for (std::size_t i = 0; i < labels.size(); ++i) {
                labels[i] = static_cast<BedChannel>(src.program->bed_labels[i]);
            }
        } else {
            scene_.program = {};
        }
        scene_.has_trim = src.trim != nullptr;
        if (src.trim) { detail::copy_trim(scene_.trim, *src.trim); }
        else { scene_.trim = {}; }
    }

    Scene scene_;
};

}  // namespace dekophony::audio::abi
