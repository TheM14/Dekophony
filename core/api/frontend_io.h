#pragma once

#include "dekophony_core.h"

// Private C calls for the CLI shipped with this build. Keep output paths,
// format decisions and channel tables owned by their respective components.
// No C++ objects or allocated buffers change owners across this boundary.
#ifdef __cplusplus
extern "C" {
#endif

// Provide space for the requested UTF-8 path plus ".atmos" and a terminator.
// Check the report against all three members of the resolved master.
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_damf_path(
    const char* requested, const char* report, char* manifest, size_t capacity);

// Borrow the indexed layout name until library unload. NULL ends the list.
// Names are UTF-8 views of the indicated length.
DEKOPHONY_API const char* DEKOPHONY_CALL dekophony_frontend_pcm_layout(
    uint32_t index, size_t* name_size, uint32_t* channels);

// Use the same WAV writer and clip decision as file tasks. Count samples
// per channel. The caller owns the interleaved PCM and receives the format
// actually selected in *format.
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_write_wav(
    const char* path, const float* pcm, size_t samples, uint32_t channels,
    uint32_t rate, uint32_t clip_action, uint32_t* format);

// Streaming variant for stdin. Destroy also discards unfinished output.
typedef struct dekophony_frontend_wav dekophony_frontend_wav;
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_open(
    const dekophony_task_config* settings, uint32_t channels, dekophony_frontend_wav** out);
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_write(
    dekophony_frontend_wav* wav, const float* pcm, size_t samples);
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_finish(
    dekophony_frontend_wav* wav, uint32_t* format);
DEKOPHONY_API void DEKOPHONY_CALL dekophony_frontend_wav_destroy(dekophony_frontend_wav* wav);

#ifdef __cplusplus
}
#endif
