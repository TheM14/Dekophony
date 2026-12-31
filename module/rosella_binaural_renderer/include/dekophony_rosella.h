/* Rosella Binaural Renderer, standalone C ABI. No core library required. */
#pragma once

#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(DEKOPHONY_BUILD_ROSELLA_DLL)
    #define DEKOPHONY_ROSELLA_API __declspec(dllexport)
  #else
    #define DEKOPHONY_ROSELLA_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_ROSELLA_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_ROSELLA_ABI_VERSION 1u

enum {
    DEKOPHONY_ROSELLA_NEAR = 1,
    DEKOPHONY_ROSELLA_FAR = 2,
    DEKOPHONY_ROSELLA_MID = 3,
    DEKOPHONY_ROSELLA_PUBLIC = 1,
    DEKOPHONY_ROSELLA_CAPTURED = 2
};

typedef struct dekophony_rosella_renderer dekophony_rosella_renderer;
typedef struct dekophony_rosella_pcm dekophony_rosella_pcm;

#pragma pack(push, 8)
typedef struct dekophony_rosella_config {
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t profile;  /* initial distance for each object, superseded by its mode commands */
    uint32_t filterbank;
    double tail_seconds;         /* literal seconds, including zero */
    const char* model_path;      /* UTF-8, borrowed until create returns */
} dekophony_rosella_config;

typedef struct dekophony_rosella_stats {
    uint64_t input_samples;      /* per channel */
    uint64_t metadata_updates;
    uint64_t transitions;
    uint32_t latency_samples;    /* compensated internally */
} dekophony_rosella_stats;
#pragma pack(pop)

static inline void dekophony_rosella_config_init(dekophony_rosella_config* config) {
    config->struct_size = sizeof(*config);
    config->abi_version = DEKOPHONY_ROSELLA_ABI_VERSION;
    config->profile = DEKOPHONY_ROSELLA_MID;
    config->filterbank = DEKOPHONY_ROSELLA_PUBLIC;
    config->tail_seconds = 5.0;
    config->model_path = NULL;
}

DEKOPHONY_ROSELLA_API uint32_t DEKOPHONY_CALL dekophony_rosella_abi_version(void);

/* Status returns use dekophony_error values. On failure the UTF-8 message
 * and optional stage last until the next status call on this thread. */
DEKOPHONY_ROSELLA_API const char* DEKOPHONY_CALL dekophony_rosella_last_error(const char** stage);

/* One renderer per programme. Calls on a renderer must be serialized. */
DEKOPHONY_ROSELLA_API int32_t DEKOPHONY_CALL dekophony_rosella_create(
    const dekophony_rosella_config* config, dekophony_rosella_renderer** renderer);
DEKOPHONY_ROSELLA_API void DEKOPHONY_CALL dekophony_rosella_destroy(dekophony_rosella_renderer* renderer);
/* The UTF-8 summary is borrowed until renderer destruction. */
DEKOPHONY_ROSELLA_API const char* DEKOPHONY_CALL dekophony_rosella_model_summary(
    const dekophony_rosella_renderer* renderer);

/* Reuse a buffer or rotate several through a writer queue. Creation returns
 * NULL on allocation failure. Release each buffer in this DLL. */
DEKOPHONY_ROSELLA_API dekophony_rosella_pcm* DEKOPHONY_CALL dekophony_rosella_pcm_create(void);
DEKOPHONY_ROSELLA_API void DEKOPHONY_CALL dekophony_rosella_pcm_destroy(dekophony_rosella_pcm* pcm);
/* 48 kHz interleaved L,R float64 pairs. Returns NULL and zero samples when
 * empty. Valid until the same buffer is reused or destroyed, independently
 * of the renderer. sample_count counts pairs, not doubles. */
DEKOPHONY_ROSELLA_API const double* DEKOPHONY_CALL dekophony_rosella_pcm_data(
    const dekophony_rosella_pcm* pcm, uint64_t* sample_count);

/* Each successful call replaces the PCM in output. Input is borrowed only
 * for render. Submit consecutive frames from PTS 0. Drain once at EOF. */
DEKOPHONY_ROSELLA_API int32_t DEKOPHONY_CALL dekophony_rosella_render(
    dekophony_rosella_renderer* renderer, const dekophony_object_frame* frame, dekophony_rosella_pcm* output);
DEKOPHONY_ROSELLA_API int32_t DEKOPHONY_CALL dekophony_rosella_finish(
    dekophony_rosella_renderer* renderer, dekophony_rosella_pcm* output);
DEKOPHONY_ROSELLA_API int32_t DEKOPHONY_CALL dekophony_rosella_reset(dekophony_rosella_renderer* renderer);
DEKOPHONY_ROSELLA_API int32_t DEKOPHONY_CALL dekophony_rosella_get_stats(
    const dekophony_rosella_renderer* renderer, dekophony_rosella_stats* stats);

#ifdef __cplusplus
} /* extern "C" */
#endif
