/* JOC reconstruction. No decoder or renderer session is required. */
#pragma once

#include "dekophony_core.h" /* diagnostic frame and EMDF records */
#include "dekophony_core_pcm.h"
#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(dekophony_joc_EXPORTS)
    #define DEKOPHONY_JOC_API __declspec(dllexport)
  #else
    #define DEKOPHONY_JOC_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_JOC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_JOC_ABI_VERSION 1u
DEKOPHONY_JOC_API uint32_t DEKOPHONY_CALL dekophony_joc_abi_version(void);
DEKOPHONY_JOC_API const char* DEKOPHONY_CALL dekophony_joc_last_error(const char** stage);

typedef struct dekophony_joc_rebuilder dekophony_joc_rebuilder;
typedef struct dekophony_joc_output dekophony_joc_output;

#pragma pack(push, 8)
typedef struct dekophony_joc_statistics {
    uint64_t frames;
    uint64_t oamd_payloads;
    uint64_t missing_joc_frames;
    uint64_t truncated_joc_frames;
    uint64_t objects_clamped_frames;
    uint64_t bad_parameter_band_frames;
    uint64_t bad_offset_ts_frames;
    uint64_t trailing_data_frames;
    uint64_t extra_container_frames;
    uint64_t chanmap_pair_mismatch_frames;
    uint64_t bed_mask_mismatch_frames;
    uint32_t last_object_count;
    double last_clipgain;
} dekophony_joc_statistics;

typedef struct dekophony_joc_summary {
    uint32_t payload_count, object_count, oamd_object_count;
    double clipgain;
} dekophony_joc_summary;
#pragma pack(pop)

/* native_threads counts the caller. 0 selects a single thread. Values above 15 use 15.
 * frame_limit 0 reads all frames. lock_initial_phase is 0 for streams, 1 for legacy file tasks. */
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_create(
    double gain_db, uint32_t native_threads, uint32_t object_delay_samples,
    uint64_t frame_limit, uint32_t lock_initial_phase, dekophony_joc_rebuilder** out);
DEKOPHONY_JOC_API void DEKOPHONY_CALL dekophony_joc_destroy(dekophony_joc_rebuilder* session);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_push_metadata(
    dekophony_joc_rebuilder* session, const uint8_t* data, size_t size);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_finish_metadata(dekophony_joc_rebuilder* session);
DEKOPHONY_JOC_API uint32_t DEKOPHONY_CALL dekophony_joc_ready(const dekophony_joc_rebuilder* session);
DEKOPHONY_JOC_API uint32_t DEKOPHONY_CALL dekophony_joc_layout(const dekophony_joc_rebuilder* session);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_get_stats(
    const dekophony_joc_rebuilder* session, dekophony_joc_statistics* out);

/* Use one buffer per in-flight frame. A successful rebuild lends the frame,
   including nested metadata, until the next rebuild into this buffer or its destruction. */
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_output_create(dekophony_joc_output** out);
DEKOPHONY_JOC_API void DEKOPHONY_CALL dekophony_joc_output_destroy(dekophony_joc_output* output);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_rebuild(
    dekophony_joc_rebuilder* session, const dekophony_core_pcm_frame* pcm, dekophony_joc_output* output);
DEKOPHONY_JOC_API const dekophony_object_frame* DEKOPHONY_CALL dekophony_joc_output_frame(
    const dekophony_joc_output* output);

/* Optional file diagnostics. On success an absent item sets present to zero or name to NULL. */
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_inspect(
    const uint8_t* data, size_t size, uint64_t index, dekophony_joc_summary* summary, uint32_t* present);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_probe_trim(
    const uint8_t* data, size_t size, dekophony_program_trim* trim, uint32_t* present);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_describe_bed(
    const dekophony_joc_output* output, const char** name, uint32_t* channels);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_parse_id14(
    const uint8_t* payload, size_t size, dekophony_frame_params* params);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_parse_eac3_frame(
    const uint8_t* frame, size_t size, dekophony_frame_params* params, dekophony_emdf_info* emdf);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_extract_payload(
    const uint8_t* frame, size_t size, const dekophony_emdf_payload_info* payload,
    uint8_t* out, size_t capacity, size_t* out_size);
DEKOPHONY_JOC_API int32_t DEKOPHONY_CALL dekophony_joc_check_id14_padding(
    const uint8_t* payload, size_t size, uint32_t* trailing_bits);

#ifdef __cplusplus
} /* extern "C" */
#endif
