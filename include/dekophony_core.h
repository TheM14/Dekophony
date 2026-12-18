/*
 * dekophony_core.h -- Dekophony public C ABI.
 *
 * File processing uses dekophony_task_validate and dekophony_task_execute. For host-owned
 * I/O see dekophony_stream.h. The bitstream functions below expose ID14 parameters
 * and EMDF records for diagnostics. For full scene data and PCM together,
 * use the object frame stream endpoints and dekophony_object_audio.h.
 *
 * Zero-initialize input structures and set their size and version fields
 * where present. File task configurations are versioned separately. Set
 * struct_version to DEKOPHONY_TASK_CONFIG_VERSION and struct_size to
 * sizeof(dekophony_task_config). The library checks both before reading fields.
 * Keep borrowed strings, callbacks and cancellation tokens valid through
 * the call. File paths are UTF-8.
 *
 * Check dekophony_error for operations that return it. Validation returns issues
 * and file tasks report runtime errors in dekophony_task_result. Copy thread-local
 * diagnostics before making another call on the same thread.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>

#include "dekophony/call.h"
#include "dekophony_input.h"
#include "dekophony_version.h"

#define DEKOPHONY_ABI_VERSION 8u
#define DEKOPHONY_FRAME_PARAMS_VERSION 2u
#define DEKOPHONY_EMDF_INFO_VERSION 2u
#define DEKOPHONY_TASK_CONFIG_VERSION 6u
#define DEKOPHONY_TASK_RESULT_VERSION 2u
#define DEKOPHONY_EVENT_VERSION 1u

/* DEKOPHONY_STATIC: this branch exists for building the sources directly into an application, where nothing is imported or exported. */
#if defined(DEKOPHONY_STATIC)
  #define DEKOPHONY_API
#elif defined(_WIN32)
  #if defined(DEKOPHONY_BUILD_DLL)
    #define DEKOPHONY_API __declspec(dllexport)
  #else
    #define DEKOPHONY_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Fixed layout constants (single source of truth for every frontend)  */
/* ------------------------------------------------------------------ */
enum {
    DEKOPHONY_FRAME_SAMPLES = 1536,          /* E-AC-3 frame = 24 * 64          */
    DEKOPHONY_TIMESLOTS = 24,
    DEKOPHONY_SUBBANDS = 64,
    DEKOPHONY_CORE_CHANNELS = 5,             /* L R C Ls Rs (JOC order)         */
    DEKOPHONY_MAX_CORE_CHANNELS = 7,         /* dmx_config_idx 1/2/4 declare 7  */
    DEKOPHONY_OUTPUT_CHANNELS = 16,          /* ch0 = LFE, ch1..15 = objects    */
    DEKOPHONY_MAX_OBJECTS = 15,
    DEKOPHONY_MAX_DPOINTS = 2,
    DEKOPHONY_MAX_PARAMETER_BANDS = 23,
    DEKOPHONY_MAX_EMDF_PAYLOADS = 16,
    DEKOPHONY_SPEAKER_BLOCK_SAMPLES = 32,
    DEKOPHONY_BINAURAL_BLOCK_SAMPLES = 512,
    DEKOPHONY_BINAURAL_QMF_BANDS = 64,
    DEKOPHONY_BINAURAL_HYBRID_BANDS = 77,
    DEKOPHONY_QMF_HOP_SAMPLES = 64,
    DEKOPHONY_BINAURAL_LATENCY_SAMPLES = 961, /* Rosella Public filterbank */
    DEKOPHONY_LFE_DELAY_SAMPLES = 1217
};

/* ------------------------------------------------------------------ */
/* [T1] library / error surface                                        */
/* ------------------------------------------------------------------ */
#include "dekophony/error.h"

DEKOPHONY_API uint32_t DEKOPHONY_CALL dekophony_abi_version(void);
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_version_string(void);
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_build_info(void);
/* Struct sizes, so a binding can assert its layout matches the library instead of
 * assuming (mismatches are otherwise silent memory corruption). */
DEKOPHONY_API uint32_t DEKOPHONY_CALL dekophony_event_size(void);
DEKOPHONY_API uint32_t DEKOPHONY_CALL dekophony_task_config_size(void);
DEKOPHONY_API uint32_t DEKOPHONY_CALL dekophony_task_result_size(void);
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_error_name(dekophony_error code);
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_error_stage(dekophony_error code);
/* Thread-local detail from bitstream and streaming calls that record it. */
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_last_error_detail(void);

/* ------------------------------------------------------------------ */
/* [T2] bitstream / verification tier                                  */
/* ------------------------------------------------------------------ */

/* One EMDF payload directory entry.  bit_offset is the MSB-first bit
 * position of the payload's first byte inside the syncframe, exactly as the
 * EMDF container syntax defines it (payloads are not byte aligned in general). */
typedef struct dekophony_emdf_payload_info {
    uint8_t  id;
    uint8_t  reserved[3];
    uint32_t sample_offset;      /* EMDF outer smpoffst: variable_bits(11)    */
    uint32_t bit_offset;
    uint32_t size;               /* payload bytes */
} dekophony_emdf_payload_info;

typedef struct dekophony_emdf_info {
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t start_bit;          /* container syncword bit position */
    uint32_t container_bytes;    /* 4 + declared length */
    uint32_t payload_count;
    uint32_t reserved;
    dekophony_emdf_payload_info payloads[DEKOPHONY_MAX_EMDF_PAYLOADS];
} dekophony_emdf_info;

/* Per-object ID14/JOC descriptor plus its dequantized matrix.
 * dq[dp][ch][pb] is zero filled outside [0,n_dpoints) x [0,n_channels) x
 * [0,n_bands).  Absent objects are entirely zero.  offset_ts holds the raw
 * 5-bit JOC offsets (legal range 0..23, strictly increasing per object). */
typedef struct dekophony_object_params {
    uint8_t  present;
    uint8_t  num_bands_idx;
    uint8_t  n_bands;
    uint8_t  sparse;             /* 0 = dense (MTX), 1 = sparse (IDX+VEC) */
    uint8_t  quant_idx;          /* 0 = 96 levels, 1 = 192 levels        */
    uint8_t  slope_idx;          /* 0 = interpolate, 1 = step at offset_ts */
    uint8_t  num_dpoints_bits;
    uint8_t  n_dpoints;
    uint8_t  offset_ts[DEKOPHONY_MAX_DPOINTS];
    uint8_t  reserved[2];
    double   dq[DEKOPHONY_MAX_DPOINTS][DEKOPHONY_MAX_CORE_CHANNELS][DEKOPHONY_MAX_PARAMETER_BANDS];
} dekophony_object_params;

/* Per-frame JOC parse status (dekophony_frame_params.status).  A non-zero status makes
 * the frame invalid for rendering: the renderer holds the previous matrices or
 * passes the core PCM through instead of decoding the matrix.  Statuses 3 and 7
 * still carry the complete header and object list for diagnostics; statuses 2
 * and 4 stop the parse after the failing header field, and 7 stops inside
 * joc_data, so only the per-object matrices are missing there. */
enum {
    DEKOPHONY_FRAME_STATUS_OK = 0,
    DEKOPHONY_FRAME_STATUS_UNSUPPORTED_DMX = 2,    /* joc_dmx_config_idx outside 0..4  */
    DEKOPHONY_FRAME_STATUS_OBJECTS_CLAMPED = 3,    /* declared object count above 15   */
    DEKOPHONY_FRAME_STATUS_BAD_PARAMETER_BAND = 4, /* unknown num_bands index          */
    DEKOPHONY_FRAME_STATUS_BAD_OFFSET_TS = 5,      /* offset_ts outside 0..23 or not   */
                                             /* strictly increasing              */
    DEKOPHONY_FRAME_STATUS_TRAILING_DATA = 6,      /* bytes after joc_data alignment   */
    /* The 30 fixed bits are present, but the object parameters or matrix
     * data are incomplete. The frame cannot supply a new matrix. */
    DEKOPHONY_FRAME_STATUS_TRUNCATED = 7
};

typedef struct dekophony_frame_params {
    uint32_t struct_size;
    uint32_t struct_version;
    uint8_t  dmx_config_idx;
    uint8_t  num_objects_bits;
    uint8_t  ext_config_idx;
    uint8_t  n_objects;
    uint8_t  n_channels;         /* 5 or 7 */
    uint8_t  clipgain_x_bits;
    uint8_t  clipgain_y_bits;
    uint8_t  objects_clamped;    /* num_objects_bits+1 exceeded 15            */
    uint32_t seq_count;          /* 10-bit JOC sequence counter              */
    uint32_t present_mask;       /* bit i == object i present */
    uint8_t  status;             /* DEKOPHONY_FRAME_STATUS_*                       */
    uint8_t  reserved[3];
    uint32_t data_end_bits;      /* bit position just after joc_data          */
    uint32_t trailing_bits;      /* bits left after joc_data (padding/ext)    */
    uint8_t  tail_bytes[8];      /* first up to 8 trailing bytes, for A/B     */
    double   clipgain;           /* 2^(x-4) * (1 + y/32), bit-exact           */
    dekophony_object_params objects[DEKOPHONY_MAX_OBJECTS];
} dekophony_frame_params;

/* Parse an EMDF ID14 (JOC) payload. The 12-bit joc_header, 8-bit clipgain
 * and 10-bit sequence count must fit, or the call returns
 * DEKOPHONY_ERR_BITSTREAM_TRUNCATED. A later short read can return DEKOPHONY_OK with
 * DEKOPHONY_FRAME_STATUS_TRUNCATED. Check status before using object data. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_parse_id14(const uint8_t* payload, size_t payload_size,
                                          dekophony_frame_params* out_params);

/* Locate the contiguous JOC EMDF container inside one E-AC-3 syncframe and
 * parse its ID14 payload.  out_emdf may be NULL.  A damaged ID14 payload is
 * reported through out_params->status like dekophony_parse_id14(); an incomplete
 * container stays a transport error. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_parse_eac3_frame(const uint8_t* frame, size_t frame_size,
                                                dekophony_frame_params* out_params,
                                                dekophony_emdf_info* out_emdf);

/* Copy one payload's bytes out of a syncframe (MSB-first bit extraction, which
 * equals a memcpy for byte-aligned containers).  out_size receives the payload
 * byte count; pass out == NULL to query only the size. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_extract_payload(const uint8_t* frame, size_t frame_size,
                                               const dekophony_emdf_payload_info* payload,
                                               uint8_t* out, size_t out_capacity,
                                               size_t* out_size);

/* E-AC-3 syncframe traversal: given the offset of a frame start, report its
 * byte length so a host can walk a bare E-AC-3 stream without duplicating
 * frmsiz logic.  Rejects resynchronisation (no silent recovery). */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_eac3_frame_bytes(const uint8_t* data, size_t size,
                                                size_t offset, size_t* out_frame_bytes);

/* Strict trailing-bit check for the JOC payload (A/B robustness corpus).
 * Returns DEKOPHONY_ERR_BITSTREAM_PADDING when more than 7 bits are left over or the
 * leftover bits are not zero, and DEKOPHONY_ERR_BITSTREAM_TRUNCATED when the payload
 * ends inside joc_data. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_check_id14_padding(const uint8_t* payload, size_t payload_size,
                                                  uint32_t* out_trailing_bits);

/* ================================================================== */
/* [T1] host tier: task, telemetry and control                         */
/* ================================================================== */

/* ---- 1. events ---------------------------------------------------- */
/*
 * Events carry state only: frame/sample counters, stage, progress, statistics,
 * warnings, errors and paths.  Audio never travels through an event; a fixed
 * size POD with no pointers keeps that enforceable (see the static assertion in
 * the implementation).
 */
typedef enum dekophony_event_type {
    DEKOPHONY_EV_TASK_STARTED = 0x0001,
    DEKOPHONY_EV_TASK_STATE_CHANGED = 0x0002,
    DEKOPHONY_EV_TASK_COMPLETED = 0x0003,
    DEKOPHONY_EV_TASK_FAILED = 0x0004,
    DEKOPHONY_EV_TASK_CANCELLED = 0x0005,
    DEKOPHONY_EV_INPUT_OPENED = 0x0101,
    DEKOPHONY_EV_METADATA_INDEXED = 0x0103,
    DEKOPHONY_EV_HRTF_LOADED = 0x0110,
    DEKOPHONY_EV_RENDERER_INITIALIZED = 0x0120,
    DEKOPHONY_EV_PROGRESS = 0x0201,
    DEKOPHONY_EV_STAGE_CHANGED = 0x0202,
    DEKOPHONY_EV_JOC_FRAME_STATS = 0x0301,
    DEKOPHONY_EV_OAMD_STATS = 0x0302,
    DEKOPHONY_EV_OUTPUT_STATS = 0x0303,
    DEKOPHONY_EV_OUTPUT_OPENED = 0x0401,
    DEKOPHONY_EV_OUTPUT_FORMAT_DECIDED = 0x0402,
    DEKOPHONY_EV_OUTPUT_FINALIZED = 0x0403,
    DEKOPHONY_EV_LOG = 0x0501,
    DEKOPHONY_EV_WARNING = 0x0502,
    DEKOPHONY_EV_ERROR = 0x0503
} dekophony_event_type;

typedef enum dekophony_stage {
    DEKOPHONY_STAGE_IDLE = 0,
    DEKOPHONY_STAGE_INPUT = 1,
    DEKOPHONY_STAGE_METADATA = 2,
    DEKOPHONY_STAGE_DECODE = 3,
    DEKOPHONY_STAGE_JOC = 4,
    DEKOPHONY_STAGE_RENDER = 5,
    DEKOPHONY_STAGE_OUTPUT = 6,
    DEKOPHONY_STAGE_DONE = 7
} dekophony_stage;

enum { DEKOPHONY_LOG_TRACE = 0, DEKOPHONY_LOG_DEBUG = 1, DEKOPHONY_LOG_INFO = 2, DEKOPHONY_LOG_NOTICE = 3,
       DEKOPHONY_LOG_WARNING = 4, DEKOPHONY_LOG_ERROR = 5, DEKOPHONY_LOG_FATAL = 6 };

typedef struct dekophony_event {
    uint32_t struct_size;
    uint32_t type;
    uint64_t sequence;
    uint64_t timestamp_us;
    uint64_t current_frame;
    uint64_t total_frames;
    uint64_t current_sample;
    uint64_t total_samples;
    uint32_t stage;
    uint32_t backend;
    double progress;              /* 0..1, -1 = unknown */
    double elapsed_seconds;
    double realtime_factor;
    uint64_t output_samples;
    uint64_t output_bytes;
    double output_duration_seconds;
    dekophony_error error_code;
    uint32_t log_level;
    char stage_name[32];
    char message[256];
} dekophony_event;

typedef void (DEKOPHONY_CALL *dekophony_event_fn)(void* user, const dekophony_event* event);

typedef struct dekophony_event_sink {
    uint32_t struct_size;
    dekophony_event_fn callback;
    void* user;
    uint32_t min_type;   /* 0 = no filter */
    uint32_t max_type;   /* 0 = no filter */
} dekophony_event_sink;

/* ---- 2. cancellation ---------------------------------------------- */
typedef struct dekophony_cancel_token dekophony_cancel_token;

DEKOPHONY_API dekophony_cancel_token* DEKOPHONY_CALL dekophony_cancel_token_create(void);
DEKOPHONY_API void DEKOPHONY_CALL dekophony_cancel_token_request(dekophony_cancel_token* token);
DEKOPHONY_API int32_t DEKOPHONY_CALL dekophony_cancel_token_is_requested(const dekophony_cancel_token* token);
DEKOPHONY_API void DEKOPHONY_CALL dekophony_cancel_token_destroy(dekophony_cancel_token* token);

/* ---- 3. task configuration and results ---------------------------- */
typedef enum dekophony_operation {
    DEKOPHONY_OP_ADM_BWF = 0,
    DEKOPHONY_OP_SPEAKER = 1,
    DEKOPHONY_OP_BINAURAL = 2,
    DEKOPHONY_OP_DAMF = 3
} dekophony_operation;

typedef enum dekophony_output_format {
    DEKOPHONY_FORMAT_FLOAT32 = 0,
    DEKOPHONY_FORMAT_PCM24 = 1
} dekophony_output_format;

typedef enum dekophony_binaural_mode {
    DEKOPHONY_BINAURAL_OFF = 0,
    DEKOPHONY_BINAURAL_NEAR = 1,
    DEKOPHONY_BINAURAL_FAR = 2,
    DEKOPHONY_BINAURAL_MID = 3
} dekophony_binaural_mode;

typedef enum dekophony_trajectory_mode {
    DEKOPHONY_TRAJECTORY_COMPACT = 0,
    DEKOPHONY_TRAJECTORY_DENSE64 = 1
} dekophony_trajectory_mode;

/* What to do when an int24 WAV would clip (peak outside [-1, 1]).  Mirrors the
 * reference CLI's --clip-action. ADM BWF and DAMF always use int24 and apply
 * global attenuation to -0.1 dBFS when the master sample peak exceeds 1. */
typedef enum dekophony_clip_action {
    DEKOPHONY_CLIP_ASK = 0,      /* prompt on stdin; an error when stdin is not a terminal */
    DEKOPHONY_CLIP_CONTINUE = 1, /* write int24, truncating out-of-range values */
    DEKOPHONY_CLIP_FLOAT32 = 2,  /* switch the output to float32 */
    DEKOPHONY_CLIP_ABORT = 3     /* fail the task */
} dekophony_clip_action;

/* Which 64-QMF / 77-hybrid filterbank the Rosella .personalized_headphone path
 * renders through.  The two banks differ in coefficients, hybrid tap count,
 * high-band slot delay and total latency. */
typedef enum dekophony_rosella_filterbank {
    DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC = 1,  /* 13-tap hybrid, 6-slot delay, 961 samples */
    DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED = 2 /* 11-tap hybrid, 3-slot delay, 448 samples */
} dekophony_rosella_filterbank;

enum { DEKOPHONY_TASK_F_SKIP_SHA256 = 1u, DEKOPHONY_TASK_F_KEEP_INTERMEDIATE = 2u,
       DEKOPHONY_TASK_F_QUIET = 4u, DEKOPHONY_TASK_F_METADATA_ONLY = 8u };

typedef struct dekophony_task_config {
    uint32_t struct_size;
    uint32_t struct_version;

    /* input */
    const char* input_path;        /* .eac3/.ec3/.m4a/... */
    const char* bed_path;          /* NULL = decode core PCM natively */
    const char* work_dir;          /* NULL = a temporary directory */
    double eac3_drc_scale;         /* 0 = DRC off (reference default) */
    int32_t eac3_target_level;     /* -31..0, 0 = not applied */

    /* output */
    uint32_t operation;
    const char* output_path;
    uint32_t output_format;        /* requested format for speaker/binaural */
    uint32_t flags;
    uint32_t clip_action;          /* dekophony_clip_action; DEKOPHONY_CLIP_ASK by default */

    /* rendering */
    const char* speaker_layout_name;
    uint32_t speaker_metadata_offset;   /* default 1473 */
    uint32_t binaural_mode;
    const void* reserved_binaural[2]; /* keep zero for ABI compatibility */
    double binaural_tail_seconds;       /* default 5.0 */
    double binaural_tail_threshold;     /* binaural only, 0 selects the default 1e-8 */
    uint32_t binaural_chunk_frames;     /* accepted for CLI parity; no effect */

    /* Master export */
    uint32_t adm_binaural_mode;         /* 0 off, 1 near, 2 far, 3 mid, 4 unspecified */
    uint32_t trajectory_mode;

    /* generic */
    uint32_t object_delay_samples;      /* default 1473 */
    double gain_db;                     /* default 0 */
    uint64_t duration_frames;           /* 0 = the whole stream */
    uint32_t progress_interval_frames;  /* default 1000 */
    uint32_t native_threads;            /* JOC threads including caller. 0 selects 1, maximum 15. */

    /* diagnostics */
    uint32_t print_metadata;            /* 0 none, 1 summary, 2 per frame */
    const char* metadata_json_path;     /* NULL = no JSON summary */

    dekophony_cancel_token* cancel;           /* optional */

    const char* personalized_headphone_path; /* Rosella .personalized_headphone input */
    uint32_t rosella_filterbank;        /* dekophony_rosella_filterbank; 0 = PUBLIC */
    uint32_t reserved_binaural_flags; /* keep zero */

    /* Output bed only. NULL selects ADM 5.1 or DAMF 0.1.
     * Both accept "5.1", "7.1", "7.1.2". DAMF also accepts "0.1". */
    const char* bed_layout;
} dekophony_task_config;

typedef enum dekophony_task_status {
    DEKOPHONY_TASK_OK = 0,
    DEKOPHONY_TASK_FAILED = 1,
    DEKOPHONY_TASK_CANCELLED = 2
} dekophony_task_status;

typedef struct dekophony_task_result {
    uint32_t struct_size;
    uint32_t struct_version;
    uint32_t status;
    uint32_t error_code;
    char error_message[512];
    char error_stage[32];
    uint64_t input_frames;
    uint64_t output_samples;
    double duration_sec;
    uint32_t output_format_actual;
    double output_peak;           /* before quantization, after any master attenuation */
    /* Rendered WAV counts sample frames with any channel above full scale, once per time index
       before tail trimming. ADM BWF and DAMF report zero after master peak protection. */
    uint64_t output_over_unity_values;
    uint64_t output_file_bytes;   /* DAMF size and hash refer to the .atmos manifest */
    char output_sha256[65];       /* empty when skipped */
    uint64_t oamd_payloads;
    uint64_t oamd_transitions;
    double t_decode_bed;
    double t_render;
    double t_write;
    double t_total;
    double t_render_dsp;          /* speaker/binaural DSP calls only; 0 for ADM and DAMF */
    double t_write_file;          /* disk writes including the finalize; >= t_write */
} dekophony_task_result;

typedef struct dekophony_validation_issue {
    dekophony_error code;
    uint32_t severity;            /* 0 = info, 1 = warning, 2 = error */
    char field[48];
    char message[256];
} dekophony_validation_issue;

/* ---- 4. entry points ---------------------------------------------- */
/* Fills `issues` (up to `capacity`) and reports how many were produced.
 * Returns DEKOPHONY_OK when no *error*-severity issue was found. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_task_validate(const dekophony_task_config* config,
                                             dekophony_validation_issue* issues, uint32_t capacity,
                                             uint32_t* count);

/* Runs the whole task on the calling thread.  `sink` may be NULL; `out` may be
 * NULL.  On cancellation the partial output is removed and DEKOPHONY_ERR_CANCELLED is
 * returned with out->status = DEKOPHONY_TASK_CANCELLED. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_task_execute(const dekophony_task_config* config,
                                            const dekophony_event_sink* sink, dekophony_task_result* out);

/* A report is delivered once, on the calling thread, after a task with a
 * readable config finishes (including a failed task). JSON includes the
 * input peak and attenuation for a completed master. The UTF-8 bytes are
 * borrowed for this callback only. Size excludes the trailing NUL. */
typedef void (DEKOPHONY_CALL *dekophony_report_fn)(void* user, const char* json, size_t size);

DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_task_execute_with_report(
    const dekophony_task_config* config, const dekophony_event_sink* sink,
    dekophony_task_result* out, dekophony_report_fn report, void* user);

/* Same report and lifetime contract. NULL selection uses automatic track selection. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_task_execute_with_input(
    const dekophony_task_config* config, const dekophony_input_selection* selection,
    const dekophony_event_sink* sink, dekophony_task_result* out, dekophony_report_fn report, void* user);

/* Serialises the stable subset of the result as JSON (no environment fields -
 * those belong to the frontend).  `needed` receives the required size including
 * the terminator; a NULL buffer queries only the size. */
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_task_result_to_json(const dekophony_task_result* result, char* buffer,
                                                   size_t capacity, size_t* needed);

/* The streaming (push/pull) tier lives in "dekophony_stream.h" so an embedder can
 * include the narrow surface without the bitstream/verification tier. */

#ifdef __cplusplus
} /* extern "C" */
#endif
