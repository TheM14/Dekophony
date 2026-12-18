/* E-AC-3 file input and decoder sessions. All paths are UTF-8. */
#pragma once

#include "dekophony_core_pcm.h"
#include "dekophony_input.h"
#include "dekophony/call.h"
#include "dekophony/error.h"
#include <stddef.h>

#if defined(_WIN32)
  #if defined(dekophony_eac3_EXPORTS)
    #define DEKOPHONY_EAC3_API __declspec(dllexport)
  #else
    #define DEKOPHONY_EAC3_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_EAC3_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_EAC3_ABI_VERSION 1u
DEKOPHONY_EAC3_API uint32_t DEKOPHONY_CALL dekophony_eac3_abi_version(void);
DEKOPHONY_EAC3_API const char* DEKOPHONY_CALL dekophony_eac3_last_error(const char** stage);

typedef struct dekophony_eac3_decoder dekophony_eac3_decoder;
typedef struct dekophony_eac3_input dekophony_eac3_input;
typedef struct dekophony_eac3_scan dekophony_eac3_scan;

/* Default elementary-stream decoder. No external executable or temporary PCM. */
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_create_default(dekophony_eac3_decoder** out);
/* ABI 1 compatibility alias for create_default. Both path arguments are ignored. */
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_create_ffmpeg(
    const char* executable, const char* work_dir, dekophony_eac3_decoder** out);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_create_pcm(
    const char* f32le_path, dekophony_eac3_decoder** out);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_check(const dekophony_eac3_decoder* decoder);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_open(
    dekophony_eac3_decoder* decoder, const char* elementary_path, uint32_t layout,
    uint64_t frame_count, double drc_scale, int32_t target_level, uint64_t frame_limit);
/* On success and !eof the decoder owns the PCM up to its next read, close, open or destroy. */
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_read(
    dekophony_eac3_decoder* decoder, dekophony_core_pcm_frame* frame, uint32_t* eof);
DEKOPHONY_EAC3_API void DEKOPHONY_CALL dekophony_eac3_close(dekophony_eac3_decoder* decoder);
DEKOPHONY_EAC3_API void DEKOPHONY_CALL dekophony_eac3_destroy(dekophony_eac3_decoder* decoder);

/* Native extraction. Keep input alive while using the prepared path.
 * The legacy executable argument is ignored. */
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_input_create(
    const char* path, const char* executable, const char* work_dir, dekophony_eac3_input** out);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_input_create_selected(
    const char* path, const dekophony_input_selection* selection, const char* work_dir, dekophony_eac3_input** out);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_input_check(const dekophony_eac3_input* input);
DEKOPHONY_EAC3_API uint32_t DEKOPHONY_CALL dekophony_eac3_input_needs_demux(const dekophony_eac3_input* input);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_input_prepare(
    dekophony_eac3_input* input, const char** path, uint64_t* frame_count);
DEKOPHONY_EAC3_API void DEKOPHONY_CALL dekophony_eac3_input_destroy(dekophony_eac3_input* input);

/* A borrowed syncframe lasts until next or destroy. Success with null data means EOF. */
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_scan_create(const char* path, dekophony_eac3_scan** out);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_scan_next(
    dekophony_eac3_scan* scan, const uint8_t** data, size_t* size, uint64_t* audio_frame_index);
DEKOPHONY_EAC3_API void DEKOPHONY_CALL dekophony_eac3_scan_destroy(dekophony_eac3_scan* scan);
DEKOPHONY_EAC3_API int32_t DEKOPHONY_CALL dekophony_eac3_syncframe_size(
    const uint8_t* data, size_t size, size_t offset, size_t* frame_bytes);

#ifdef __cplusplus
} /* extern "C" */
#endif
