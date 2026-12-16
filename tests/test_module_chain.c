/* A C host can link the component libraries directly, without dekophony_core. */
#include <stdio.h>
#include "dekophony_eac3.h"
#include "dekophony_joc.h"
#include "dekophony_multichannel_pcm.h"
#include "dekophony_equal_power.h"
#include "dekophony_rosella.h"
#include "dekophony_atmos_master.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

/* Synthetic 5.1 syncframe from the standalone Rebuilder test, with a two-block scene. */
static const uint8_t metadata[] = {
    0x0b, 0x77, 0x00, 0x13, 0x3f, 0x80, 0x00, 0x00, 0x58, 0x38,
    0x00, 0x1c, 0x02, 0xc8, 0x20, 0x00, 0xc0, 0x08, 0x23, 0x00,
    0x40, 0x02, 0x28, 0x09, 0x94, 0x18, 0xeb, 0x50, 0x03, 0x88,
    0x20, 0x00, 0x63, 0x00, 0x40, 0x00, 0x30, 0x18, 0x00, 0x00
};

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
    size_t bytes = 0;

    CHECK(dekophony_eac3_abi_version() == DEKOPHONY_EAC3_ABI_VERSION);
    CHECK(dekophony_joc_abi_version() == DEKOPHONY_JOC_ABI_VERSION);
    CHECK(dekophony_multichannel_pcm_abi_version() == DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION);
    CHECK(dekophony_equal_power_abi_version() == DEKOPHONY_EQUAL_POWER_ABI_VERSION);
    CHECK(dekophony_rosella_abi_version() == DEKOPHONY_ROSELLA_ABI_VERSION);
    CHECK(dekophony_atmos_master_abi_version() == DEKOPHONY_ATMOS_MASTER_ABI_VERSION);

    CHECK(dekophony_eac3_syncframe_size(metadata, sizeof(metadata), 0, &bytes) == DEKOPHONY_OK);
    CHECK(bytes == sizeof(metadata));
    CHECK(dekophony_joc_create(0.0, 1, 1473, 0, 0, &session) == DEKOPHONY_OK);
    CHECK(dekophony_joc_push_metadata(session, metadata, bytes) == DEKOPHONY_OK);
    CHECK(dekophony_joc_push_metadata(session, metadata, bytes) == DEKOPHONY_OK);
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
    dekophony_joc_destroy(session);
    dekophony_joc_output_destroy(next);

    /* The first output must still own its PCM and all nested metadata. */
    CHECK(frame->pts_samples == 0 && frame->pcm_planar[1217] == 0.125f);
    CHECK(frame->metadata && frame->metadata->block_count == 2);
    CHECK(frame->metadata->state_count == 2 && frame->metadata->states[0].qx == 6342);
    CHECK(dekophony_equal_power_create("2.0", NULL, NULL, &renderer) == DEKOPHONY_OK);
    CHECK(dekophony_equal_power_render(renderer, frame, stereo, 2 * 1536) == DEKOPHONY_OK);
    dekophony_equal_power_destroy(renderer);
    dekophony_joc_output_destroy(first);
    return 0;
}
