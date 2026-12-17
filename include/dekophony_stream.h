/*
 * dekophony_stream.h -- streaming (push/pull) interface of the Dekophony core.
 *
 * Choose EAC3 for paired elementary stream bytes and decoded core PCM,
 * PCM_LAYOUT for interleaved programme channels, or PCM_OBJECTS16 for
 * planar audio without scene metadata. CORE_PCM is the buffer kind paired
 * with EAC3. OBJECT_FRAME accepts variable-width PCM with scene metadata
 * through dekophony_stream_push_object_frame. The host owns I/O and buffers.
 *
 * Contract:
 *   - all state is instance-private, so several streams coexist;
 *   - a stream is NOT thread safe: push and pull must come from one thread;
 *   - rendering is stateful (matrix interpolation, gain ramps, room tail), so a
 *     new position on the timeline requires decoding to continue from the start
 *     of the stream; there is no seek in this version;
 *   - Rosella compensates its own filterbank delay (961 or 448 samples).
 *     It buffers audio in batches. Pull may return zero until a batch is ready.
 *     Call dekophony_stream_flush() at EOF to release pending audio and the room tail.
 */
#pragma once

#include "dekophony_core.h"
#include "dekophony_object_audio.h"

/* DEKOPHONY_STATIC (building the sources directly into an application): dekophony_core.h above already installs the empty DEKOPHONY_API. */
#if defined(DEKOPHONY_STATIC) && !defined(DEKOPHONY_API)
  #define DEKOPHONY_API
  #define DEKOPHONY_CALL __cdecl
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dekophony_stream dekophony_stream;

typedef enum dekophony_stream_input {
    DEKOPHONY_STREAM_IN_EAC3 = 0,          /* bare E-AC-3 syncframes (the metadata stream) */
    DEKOPHONY_STREAM_IN_PCM_OBJECTS16 = 1, /* objects16 frames, planar [16][1536] each    */
    DEKOPHONY_STREAM_IN_CORE_PCM = 3,      /* interleaved 48 kHz core PCM, 6 or 8 channels */
    DEKOPHONY_STREAM_IN_PCM_LAYOUT = 4,    /* interleaved 48k f32, mapped by pcm_layout */
    DEKOPHONY_STREAM_IN_OBJECT_FRAME = 5   /* dekophony_object_frame, actual length */
} dekophony_stream_input;

typedef enum dekophony_stream_output {
    DEKOPHONY_STREAM_OUT_PCM_OBJECTS16 = 0, /* objects16 frames, planar [16][1536] each    */
    DEKOPHONY_STREAM_OUT_SPEAKER = 1,       /* interleaved [samples][channels] f32         */
    DEKOPHONY_STREAM_OUT_BINAURAL = 2,      /* interleaved [samples][2] f32                */
    DEKOPHONY_STREAM_OUT_OBJECT_FRAME = 3   /* synchronous callback, no PCM pull          */
} dekophony_stream_output;

/* By default zero selects the five-second tail. Set this bit to request
 * the literal duration, including zero, without changing the config size. */
enum { DEKOPHONY_STREAM_F_EXPLICIT_TAIL = 1u };

typedef struct dekophony_stream_config {
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t input;
    uint32_t output;
    const char* speaker_layout_name;
    uint32_t speaker_metadata_offset; /* default 0 for PCM_LAYOUT, per-frame for OBJECT_FRAME, else 1473 */
    uint32_t binaural_mode;           /* near|mid|far; 0 means mid */
    const void* reserved_binaural[2]; /* keep zero for ABI compatibility */
    double binaural_tail_seconds;     /* default 5.0 */
    uint32_t object_delay_samples;    /* default 0 for PCM_LAYOUT, per-frame for OBJECT_FRAME, else 1473 */
    double gain_db;                   /* default 0 */
    uint32_t native_threads;          /* JOC threads including caller. 0 selects 1, maximum 15. */
    uint32_t rosella_filterbank;      /* dekophony_rosella_filterbank; Rosella input, 0 = PUBLIC */
    const char* personalized_headphone_path; /* Rosella .personalized_headphone input */
    uint32_t reserved_binaural_flags; /* 0 or DEKOPHONY_STREAM_F_EXPLICIT_TAIL */
    /* PCM_LAYOUT input: "2.0", "5.1", "7.1", or NULL/"" to infer by channels. */
    const char* pcm_layout;
} dekophony_stream_config;

typedef struct dekophony_stream_buffer {
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t kind;         /* which dekophony_stream_input/output this buffer carries */
    uint32_t channels;
    uint32_t sample_rate;
    uint32_t sample_count; /* in: capacity / out: produced (per channel) */
    uint32_t byte_count;   /* in: capacity / out: consumed or produced bytes */
    uint32_t reserved;
    const uint8_t* bytes;  /* EAC3 input */
    const float* pcm;      /* PCM input */
    uint8_t* out_bytes;    /* reserved for encoded outputs */
    float* out_pcm;        /* PCM output */
} dekophony_stream_buffer;

typedef struct dekophony_stream_status_info {
    uint32_t struct_size;
    uint32_t struct_version;
    uint64_t frames_in;
    uint64_t frames_out;
    uint64_t samples_in;
    uint64_t samples_out;
    uint64_t bytes_in;
    uint64_t buffered_samples; /* rendered but not yet pulled, per channel */
    uint64_t oamd_payloads;
    uint64_t oamd_transitions;
    /* Metadata the renderer had to work around, per audio frame: no JOC payload at
     * all, an ID14 payload that ends inside joc_data (that frame holds the previous
     * matrices), a declared object count clamped to 15, and a syncframe carrying a
     * second EMDF container that is not this frame's JOC metadata. */
    uint64_t missing_joc_frames;
    uint64_t objects_clamped_frames;
    uint64_t extra_container_frames;
    /* Extra-pair identity disagreements across layers (spec 11.2 checks 1 and 2).
     * The identity is metadata only, so those frames still render. */
    uint64_t chanmap_pair_mismatch_frames;
    uint64_t bed_mask_mismatch_frames;
    uint32_t output_channels;
    uint32_t ended; /* 1 after flush() */
    /* Appended field: dekophony_stream_status() accepts the size that ends at `ended`
     * as well, so a caller built against the previous header keeps working. */
    uint64_t truncated_joc_frames;
} dekophony_stream_status_info;

DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_create(const dekophony_stream_config* config, dekophony_stream** out);

/* For OUT_OBJECT_FRAME with EAC3 or PCM_LAYOUT input. Each push or flush
 * may deliver zero or more borrowed frames. Keep callback and context live
 * until destruction. Do not re-enter this stream from the callback.
 * On callback failure, reset or destroy the stream before continuing. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_create_object_source(
    const dekophony_stream_config* config, dekophony_object_frame_callback callback,
    void* context, dekophony_stream** out);

/* Feeds EAC3 bytes, their core PCM, objects16, or ordinary PCM_LAYOUT audio.
 * consumed_samples counts accepted samples per channel from this call,
 * including samples buffered until a complete frame is available. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_push(dekophony_stream* stream, const dekophony_stream_buffer* input,
                                           uint32_t* consumed_samples, uint32_t* consumed_bytes);

/* Only for IN_OBJECT_FRAME with speaker or binaural output. Synchronously
 * consumes one complete borrowed frame, starting at PTS 0. No end padding.
 * Pull the rendered PCM as usual and flush the renderer at EOF. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_push_object_frame(
    dekophony_stream* stream, const dekophony_object_frame* frame);

/* Set sample_count to the per-channel capacity before each pull. This call
 * overwrites it with the produced count. For PCM_OBJECTS16 read multiples of
 * 1536 or reassemble the flat output into whole [16][1536] frames. Zero means
 * no buffered output is available, including after the tail is exhausted. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_pull(dekophony_stream* stream, dekophony_stream_buffer* output,
                                           uint32_t* produced_samples);

/* Marks the end of input and drains pending frames and the binaural tail.
 * PCM_LAYOUT input is padded to 1536 per channel for PCM output only.
 * Object callbacks keep the actual length. samples_in excludes padding.
 * Pull any remaining PCM afterwards. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_flush(dekophony_stream* stream);

/* Returns the instance to its initial state (kernel, ramps, timeline, room,
 * parser, counters) so the same stream can be reused for another pass. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_reset(dekophony_stream* stream);

DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_status(const dekophony_stream* stream,
                                             dekophony_stream_status_info* out);
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_stream_destroy(dekophony_stream* stream);

#ifdef __cplusplus
} /* extern "C" */
#endif
