/* 48 kHz multichannel PCM object source. */
#pragma once

#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(dekophony_multichannel_pcm_EXPORTS)
    #define DEKOPHONY_MULTICHANNEL_PCM_API __declspec(dllexport)
  #else
    #define DEKOPHONY_MULTICHANNEL_PCM_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_MULTICHANNEL_PCM_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION 1u
DEKOPHONY_MULTICHANNEL_PCM_API uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_abi_version(void);
DEKOPHONY_MULTICHANNEL_PCM_API const char* DEKOPHONY_CALL dekophony_multichannel_pcm_last_error(const char** stage);

typedef struct dekophony_pcm_source dekophony_pcm_source;
typedef struct dekophony_pcm_position { double x, y, z; } dekophony_pcm_position;

/* Static layout names. A NULL result ends enumeration. */
DEKOPHONY_MULTICHANNEL_PCM_API const char* DEKOPHONY_CALL dekophony_multichannel_pcm_layout(uint32_t index, uint32_t* channels);
DEKOPHONY_MULTICHANNEL_PCM_API uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_channels(const char* name);
/* Optional positions in non-LFE order. NULL or "auto" infers the layout. */
DEKOPHONY_MULTICHANNEL_PCM_API int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_create(
    const char* layout, uint32_t channels, double gain_db,
    const dekophony_pcm_position* positions, uint32_t position_count, dekophony_pcm_source** out);
DEKOPHONY_MULTICHANNEL_PCM_API int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_push(
    dekophony_pcm_source* source, const float* interleaved, uint64_t sample_count);
DEKOPHONY_MULTICHANNEL_PCM_API int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_finish(dekophony_pcm_source* source);
DEKOPHONY_MULTICHANNEL_PCM_API uint32_t DEKOPHONY_CALL dekophony_multichannel_pcm_ready(const dekophony_pcm_source* source);
/* Borrowed until the next pull, reset or destroy. Short frames keep their length. */
DEKOPHONY_MULTICHANNEL_PCM_API int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_pull(
    dekophony_pcm_source* source, dekophony_object_frame* frame);
DEKOPHONY_MULTICHANNEL_PCM_API int32_t DEKOPHONY_CALL dekophony_multichannel_pcm_reset(dekophony_pcm_source* source);
DEKOPHONY_MULTICHANNEL_PCM_API void DEKOPHONY_CALL dekophony_multichannel_pcm_destroy(dekophony_pcm_source* source);

#ifdef __cplusplus
} /* extern "C" */
#endif
