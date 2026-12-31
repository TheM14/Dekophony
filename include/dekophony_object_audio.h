/*
 * Borrowed object audio, independent of the core task and stream ABI.
 * All pointers are read-only and valid only for the synchronous call.
 * Use the same platform C ABI on both sides. The version covers the
 * complete graph of records, including array element layouts.
 */
#pragma once

#include <stdint.h>
#include <string.h>

#include "dekophony/call.h"
#include "dekophony/error.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_OBJECT_AUDIO_ABI_V1 1u
#define DEKOPHONY_OBJECT_AUDIO_ABI_VERSION 2u

enum {
    DEKOPHONY_OBJECT_BINAURAL_OFF = 0, DEKOPHONY_OBJECT_BINAURAL_NEAR = 1,
    DEKOPHONY_OBJECT_BINAURAL_FAR = 2, DEKOPHONY_OBJECT_BINAURAL_MID = 3
};

/* Enum constants only. Fields use fixed-width integers, flags use 0 or 1. */
enum {
    DEKOPHONY_OBJECT_BED = 0, DEKOPHONY_OBJECT_ISF = 1, DEKOPHONY_OBJECT_DYNAMIC = 2,
    DEKOPHONY_TRIM_ABSENT = 0, DEKOPHONY_TRIM_DEFAULT = 1,
    DEKOPHONY_TRIM_DISABLED = 2, DEKOPHONY_TRIM_EXPLICIT = 3,
    DEKOPHONY_TRIM_CONFIGS = 9, DEKOPHONY_TRIM_FLAGS = 16
};

enum {
    DEKOPHONY_BED_L = 0, DEKOPHONY_BED_R, DEKOPHONY_BED_C, DEKOPHONY_BED_LFE,
    DEKOPHONY_BED_LS, DEKOPHONY_BED_RS, DEKOPHONY_BED_LRS, DEKOPHONY_BED_RRS,
    DEKOPHONY_BED_TFL, DEKOPHONY_BED_TFR, DEKOPHONY_BED_TSL, DEKOPHONY_BED_TSR,
    DEKOPHONY_BED_TBL, DEKOPHONY_BED_TBR, DEKOPHONY_BED_LW, DEKOPHONY_BED_RW,
    DEKOPHONY_BED_LFE2
};

#pragma pack(push, 8)

typedef struct dekophony_object_state {
    int32_t gain_q;             /* Q12, 4096 = unity */
    int32_t priority_q;
    int32_t qx, qy, qz;         /* Q15, signed height */
    uint16_t size_q[3];
    uint16_t divergence_q;
    uint8_t not_active;
    uint8_t zone_idx;
    uint8_t enable_elevation;
    uint8_t size_mode;
    uint8_t snap;
    /* v2 only. These bytes were padding in v1 and must never be read for v1. */
    uint8_t has_binaural_mode;  /* 0 holds the previous mode, initially the renderer default */
    uint8_t binaural_mode;      /* DEKOPHONY_OBJECT_BINAURAL_* when present */
} dekophony_object_state;

typedef struct dekophony_object_timing {
    uint32_t block_offset_samples;  /* already includes scene sample_offset */
    uint32_t ramp_duration_samples;
} dekophony_object_timing;

typedef struct dekophony_object_program {
    uint8_t dynamic_object_only, lfe_present, b_bed_chan_distribute;
    uint8_t content_reserved, content_bed, content_isf, content_dynamic;
    uint32_t num_bed_objects, num_isf_objects;
    int32_t num_dynamic_objects;    /* -1 if absent */
    uint32_t bed_mask;
    int32_t isf_idx;                /* -1 if absent */
    uint32_t bed_label_count;
    const uint8_t* bed_labels;      /* DEKOPHONY_BED_* in declaration order */
} dekophony_object_program;

typedef struct dekophony_trim_config {
    uint8_t kind, presence;
    double centre, surround, height;  /* dB */
    double balance_overhead, balance_listener;
} dekophony_trim_config;

typedef struct dekophony_program_trim {
    uint32_t warp_mode, global_trim_mode;
    dekophony_trim_config configs[DEKOPHONY_TRIM_CONFIGS];
    uint32_t object_count;
    uint8_t disable_per_object[DEKOPHONY_TRIM_FLAGS]; /* legacy flags only */
} dekophony_program_trim;

typedef struct dekophony_element_size_mismatch {
    uint32_t element_ordinal, element_id;
    uint32_t declared_size_bytes, declared_end_bit, parsed_end_bit;
} dekophony_element_size_mismatch;

typedef struct dekophony_object_scene {
    uint32_t object_count;          /* declarations, including any LFE beds */
    uint32_t block_count;
    uint32_t sample_offset;
    uint32_t ramp_duration_samples; /* first block */
    const dekophony_object_timing* blocks;  /* block_count */
    const uint8_t* object_kinds;            /* object_count, DEKOPHONY_OBJECT_* */
    uint64_t state_count;                   /* object_count * block_count */
    const dekophony_object_state* states;   /* [declaration][block] */
    const dekophony_object_program* program; /* NULL for default assignment */
    const dekophony_program_trim* trim;      /* NULL for no trim update */
    uint32_t mismatch_count;
    const dekophony_element_size_mismatch* size_mismatch;
} dekophony_object_scene;

typedef struct dekophony_object_frame {
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t sample_rate;            /* 48000 Hz */
    uint32_t frame_samples;          /* per plane, including short frames */
    uint64_t pts_samples;
    int64_t outer_offset;            /* samples */
    uint32_t object_delay_samples;
    uint32_t object_count;           /* full-range PCM planes only */
    uint64_t pcm_count;              /* float values, (object_count + 1) * frame_samples */
    const float* pcm_planar;         /* [LFE, object 1, ...][sample] */
    const dekophony_object_scene* metadata;  /* NULL keeps previous scene */
} dekophony_object_frame;

#pragma pack(pop)

/* The callback returns a dekophony_error code. No exception may escape. */
typedef int32_t (DEKOPHONY_CALL *dekophony_object_frame_callback)(
    void* context, const dekophony_object_frame* frame);

static inline void dekophony_object_state_init(dekophony_object_state* state) {
    memset(state, 0, sizeof(*state));
    state->gain_q = 4096;
    state->priority_q = 32767;
    state->qx = 16384;
    state->enable_elevation = 1;
}

static inline void dekophony_object_program_init(dekophony_object_program* program) {
    memset(program, 0, sizeof(*program));
    program->num_dynamic_objects = -1;
    program->isf_idx = -1;
}

static inline void dekophony_object_frame_init(dekophony_object_frame* frame) {
    memset(frame, 0, sizeof(*frame));
    frame->struct_size = sizeof(*frame);
    frame->abi_version = DEKOPHONY_OBJECT_AUDIO_ABI_VERSION;
    frame->sample_rate = 48000;
    frame->frame_samples = 1536;
}

/* Structural checks only. The caller owns and guarantees all array extents. */
static inline int32_t dekophony_object_frame_validate(const dekophony_object_frame* frame) {
    const dekophony_object_scene* scene;
    uint32_t i;
    if (!frame || frame->struct_size != sizeof(*frame)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    if (frame->abi_version != DEKOPHONY_OBJECT_AUDIO_ABI_VERSION &&
        frame->abi_version != DEKOPHONY_OBJECT_AUDIO_ABI_V1) {
        return DEKOPHONY_ERR_NOT_SUPPORTED;
    }
    if (!frame->pcm_planar || frame->sample_rate != 48000 || !frame->frame_samples ||
        frame->pts_samples > UINT64_MAX - frame->frame_samples ||
        frame->pcm_count != ((uint64_t)frame->object_count + 1) * frame->frame_samples ||
        frame->pcm_count > PTRDIFF_MAX / sizeof(float)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    scene = frame->metadata;
    if (!scene) { return DEKOPHONY_OK; }
    if ((scene->block_count && !scene->blocks) ||
        (scene->object_count && !scene->object_kinds) ||
        scene->state_count != (uint64_t)scene->object_count * scene->block_count ||
        scene->state_count > PTRDIFF_MAX / sizeof(dekophony_object_state) ||
        (scene->state_count && !scene->states) ||
        (scene->program && scene->program->bed_label_count && !scene->program->bed_labels) ||
        (scene->mismatch_count && !scene->size_mismatch)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
#if PTRDIFF_MAX <= INT32_MAX
    if (scene->object_count > PTRDIFF_MAX || scene->block_count > PTRDIFF_MAX / sizeof(*scene->blocks) ||
        scene->mismatch_count > PTRDIFF_MAX / sizeof(*scene->size_mismatch) ||
        (scene->program && scene->program->bed_label_count > PTRDIFF_MAX)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
#endif
    for (i = 0; i < scene->object_count; ++i) {
        if (scene->object_kinds[i] > DEKOPHONY_OBJECT_DYNAMIC) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
    }
    if (frame->abi_version != DEKOPHONY_OBJECT_AUDIO_ABI_V1) {
        uint64_t j;
        for (j = 0; j < scene->state_count; ++j) {
            const dekophony_object_state* state = &scene->states[j];
            if (state->has_binaural_mode > 1 ||
                (state->has_binaural_mode && state->binaural_mode > DEKOPHONY_OBJECT_BINAURAL_MID)) {
                return DEKOPHONY_ERR_INVALID_ARGUMENT;
            }
        }
    }
    if (scene->program) {
        for (i = 0; i < scene->program->bed_label_count; ++i) {
            if (scene->program->bed_labels[i] > DEKOPHONY_BED_LFE2) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
        }
    }
    if (scene->trim) {
        for (i = 0; i < DEKOPHONY_TRIM_CONFIGS; ++i) {
            if (scene->trim->configs[i].kind > DEKOPHONY_TRIM_EXPLICIT) { return DEKOPHONY_ERR_INVALID_ARGUMENT; }
        }
    }
    return DEKOPHONY_OK;
}

#ifdef __cplusplus
} /* extern "C" */
#endif
