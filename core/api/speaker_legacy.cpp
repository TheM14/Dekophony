#define EJOC_BUILD_DLL
#include "dekophony/speaker_legacy.h"

extern "C" {

EJOC_API uint32_t EJOC_CALL ejoc_speaker_layout_channel_count(uint32_t speaker_bitfield) {
    return dekophony_equal_power_legacy()->speaker_layout_channel_count(speaker_bitfield);
}

EJOC_API ejoc_speaker_renderer_handle EJOC_CALL ejoc_speaker_renderer_create(uint32_t speaker_bitfield) {
    return dekophony_equal_power_legacy()->speaker_renderer_create(speaker_bitfield);
}

EJOC_API void EJOC_CALL ejoc_speaker_renderer_destroy(ejoc_speaker_renderer_handle handle) {
    return dekophony_equal_power_legacy()->speaker_renderer_destroy(handle);
}

EJOC_API int EJOC_CALL ejoc_speaker_renderer_reset(ejoc_speaker_renderer_handle handle) {
    return dekophony_equal_power_legacy()->speaker_renderer_reset(handle);
}

EJOC_API const char* EJOC_CALL ejoc_speaker_renderer_last_error(ejoc_speaker_renderer_handle handle) {
    return dekophony_equal_power_legacy()->speaker_renderer_last_error(handle);
}

EJOC_API int EJOC_CALL ejoc_speaker_renderer_process(
    ejoc_speaker_renderer_handle handle,
    const float* objects16_interleaved,
    uint32_t sample_count,
    uint32_t metadata_count,
    const uint32_t* metadata_offsets,
    const uint32_t* ramp_durations,
    const uint16_t* positions_q15,
    const uint8_t* region_indices,
    const uint8_t* height_enabled,
    const double* object_gains,
    const ejoc_speaker_controls* controls,
    double* output_interleaved) {
    return dekophony_equal_power_legacy()->speaker_renderer_process(
        handle, objects16_interleaved, sample_count, metadata_count, metadata_offsets, ramp_durations,
        positions_q15, region_indices, height_enabled, object_gains, controls, output_interleaved);
}

}  // extern "C"
