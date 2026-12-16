/* Dolby Equal-Power Speaker Renderer. All strings use UTF-8. */
#pragma once

#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(dekophony_equal_power_EXPORTS)
    #define DEKOPHONY_EQUAL_POWER_API __declspec(dllexport)
  #else
    #define DEKOPHONY_EQUAL_POWER_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_EQUAL_POWER_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_EQUAL_POWER_ABI_VERSION 1u
DEKOPHONY_EQUAL_POWER_API uint32_t DEKOPHONY_CALL dekophony_equal_power_abi_version(void);
DEKOPHONY_EQUAL_POWER_API const char* DEKOPHONY_CALL dekophony_equal_power_last_error(const char** stage);

typedef struct dekophony_equal_power_renderer dekophony_equal_power_renderer;

/* Static channel names in interleaved order. Zero means unknown layout. */
DEKOPHONY_EQUAL_POWER_API uint32_t DEKOPHONY_CALL dekophony_equal_power_layout(
    const char* name, const char* const** channels);

/* NULL offset follows the object frame, otherwise even zero is explicit.
 * All inputs are borrowed for this call only. */
DEKOPHONY_EQUAL_POWER_API int32_t DEKOPHONY_CALL dekophony_equal_power_create(
    const char* layout, const uint32_t* offset, const dekophony_program_trim* trim,
    dekophony_equal_power_renderer** out);

/* Caller supplies frame_samples * layout channels doubles, in sample order. */
DEKOPHONY_EQUAL_POWER_API int32_t DEKOPHONY_CALL dekophony_equal_power_render(
    dekophony_equal_power_renderer* renderer, const dekophony_object_frame* frame,
    double* interleaved, uint64_t capacity_values);
DEKOPHONY_EQUAL_POWER_API int32_t DEKOPHONY_CALL dekophony_equal_power_reset(dekophony_equal_power_renderer* renderer);
DEKOPHONY_EQUAL_POWER_API void DEKOPHONY_CALL dekophony_equal_power_destroy(dekophony_equal_power_renderer* renderer);

#ifdef __cplusplus
} /* extern "C" */
#endif
