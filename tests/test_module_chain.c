/* A C host can link the component libraries directly, without dekophony_core. */
#include <stdio.h>
#include <string.h>
#include "dekophony_eac3.h"
#include "dekophony_joc.h"
#include "dekophony_multichannel_pcm.h"
#include "dekophony_equal_power.h"
#include "dekophony_rosella.h"
#include "dekophony_atmos_master.h"
#include "support/synthetic_joc.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void) {
    static float input[6 * 1536] = {0.25f, 0.0f, 0.0f, 0.125f};
    static double stereo[2 * 1536];
    dekophony_core_pcm_frame pcm = {sizeof(pcm), DEKOPHONY_CORE_PCM_ABI_VERSION,
        DEKOPHONY_CORE_PCM_51, 48000, 0, 1536, 6 * 1536, input};
    dekophony_joc_rebuilder* session = NULL;
    dekophony_joc_output* first = NULL;
    dekophony_joc_output* next = NULL;
    dekophony_equal_power_renderer* renderer = NULL;
    const dekophony_object_frame* frame;
    uint8_t second[sizeof(synthetic_joc_frame)];
    size_t bytes = 0;

    CHECK(dekophony_eac3_abi_version() == DEKOPHONY_EAC3_ABI_VERSION);
    CHECK(dekophony_joc_abi_version() == DEKOPHONY_JOC_ABI_VERSION);
    CHECK(dekophony_multichannel_pcm_abi_version() == DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION);
    CHECK(dekophony_equal_power_abi_version() == DEKOPHONY_EQUAL_POWER_ABI_VERSION);
    CHECK(dekophony_rosella_abi_version() == DEKOPHONY_ROSELLA_ABI_VERSION);
    CHECK(dekophony_atmos_master_abi_version() == DEKOPHONY_ATMOS_MASTER_ABI_VERSION);

    CHECK(dekophony_eac3_syncframe_size(synthetic_joc_frame, sizeof(synthetic_joc_frame),
                                         0, &bytes) == DEKOPHONY_OK);
    CHECK(bytes == sizeof(synthetic_joc_frame));
    CHECK(dekophony_joc_create(0.0, 1, 1473, 0, 0, &session) == DEKOPHONY_OK);
    CHECK(dekophony_joc_push_metadata(session, synthetic_joc_frame, bytes) == DEKOPHONY_OK);
    memcpy(second, synthetic_joc_frame, bytes);
    synthetic_joc_set_sequence(second, 2);
    CHECK(dekophony_joc_push_metadata(session, second, bytes) == DEKOPHONY_OK);
    CHECK(dekophony_joc_finish_metadata(session) == DEKOPHONY_OK);
    CHECK(dekophony_joc_ready(session) && dekophony_joc_layout(session) == pcm.layout);
    CHECK(dekophony_joc_output_create(&first) == DEKOPHONY_OK);
    CHECK(dekophony_joc_output_create(&next) == DEKOPHONY_OK);
    CHECK(!dekophony_joc_output_frame(first));
    ++pcm.abi_version;
    CHECK(dekophony_joc_rebuild(session, &pcm, first) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    --pcm.abi_version;
    CHECK(dekophony_joc_rebuild(session, &pcm, first) == DEKOPHONY_OK);
    frame = dekophony_joc_output_frame(first);
    CHECK(dekophony_object_frame_validate(frame) == DEKOPHONY_OK);
    pcm.pts_samples += pcm.frame_samples;
    input[3] = 0.0f;
    CHECK(dekophony_joc_rebuild(session, &pcm, next) == DEKOPHONY_OK);
    CHECK(!dekophony_joc_ready(session));
    CHECK(dekophony_joc_output_frame(next) && dekophony_joc_output_frame(next)->pts_samples == pcm.pts_samples);
    dekophony_joc_destroy(session);
    dekophony_joc_output_destroy(next);

    /* The first output must still own its PCM and all nested metadata. */
    CHECK(frame->pts_samples == 0);
    CHECK(frame->pcm_planar[DEKOPHONY_LFE_DELAY_SAMPLES] > 0.12499f &&
          frame->pcm_planar[DEKOPHONY_LFE_DELAY_SAMPLES] < 0.12501f);
    CHECK(frame->metadata && frame->metadata->block_count == 2);
    CHECK(frame->metadata->state_count == 2 && frame->metadata->states[0].qx == 6342);
    CHECK(dekophony_equal_power_create("2.0", NULL, NULL, &renderer) == DEKOPHONY_OK);
    CHECK(dekophony_equal_power_render(renderer, frame, stereo, 2 * 1536) == DEKOPHONY_OK);
    dekophony_equal_power_destroy(renderer);
    dekophony_joc_output_destroy(first);
    return 0;
}
