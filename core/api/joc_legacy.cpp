#define EJOC_BUILD_DLL
#include "dekophony/joc_legacy.h"

extern "C" {

EJOC_API uint32_t EJOC_CALL ejoc_abi_version(void) {
    return dekophony_joc_legacy()->abi_version();
}

EJOC_API const char* EJOC_CALL ejoc_build_info(void) {
    return dekophony_joc_legacy()->build_info();
}

EJOC_API ejoc_renderer_handle EJOC_CALL ejoc_renderer_create(void) {
    return dekophony_joc_legacy()->renderer_create();
}

EJOC_API void EJOC_CALL ejoc_renderer_destroy(ejoc_renderer_handle handle) {
    return dekophony_joc_legacy()->renderer_destroy(handle);
}

EJOC_API int EJOC_CALL ejoc_renderer_reset(ejoc_renderer_handle handle) {
    return dekophony_joc_legacy()->renderer_reset(handle);
}

EJOC_API int EJOC_CALL ejoc_renderer_set_threads(ejoc_renderer_handle handle, uint32_t total_threads) {
    return dekophony_joc_legacy()->renderer_set_threads(handle, total_threads);
}

EJOC_API uint32_t EJOC_CALL ejoc_renderer_thread_count(ejoc_renderer_handle handle) {
    return dekophony_joc_legacy()->renderer_thread_count(handle);
}

EJOC_API const char* EJOC_CALL ejoc_renderer_last_error(ejoc_renderer_handle handle) {
    return dekophony_joc_legacy()->renderer_last_error(handle);
}

EJOC_API int EJOC_CALL ejoc_renderer_process(
    ejoc_renderer_handle handle,
    const float* bed_planar,
    const float* lfe,
    uint32_t core_channel_count,
    uint32_t phase_shift,
    uint32_t object_mask,
    const uint8_t* n_bands,
    const uint8_t* n_dpoints,
    const uint8_t* slope_idx,
    const uint8_t* offset_ts,
    const double* dq,
    double clipgain,
    float phase_new,  /* Linear carrier gain multiplier (unity = 1), independent of phase_shift and LFE. */
    float output_scale,
    float* output16_planar) {
    return dekophony_joc_legacy()->renderer_process(
        handle, bed_planar, lfe, core_channel_count, phase_shift, object_mask, n_bands,
        n_dpoints, slope_idx, offset_ts, dq, clipgain, phase_new, output_scale, output16_planar);
}

EJOC_API int EJOC_CALL ejoc_renderer_render_frame(ejoc_renderer_handle handle,
                                                  const ejoc_frame_input* input) {
    return dekophony_joc_legacy()->renderer_render_frame(handle, input);
}

}  // extern "C"
