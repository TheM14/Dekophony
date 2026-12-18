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

/* One Matroska SimpleBlock on track 7. Use a misleading extension to check
 * that content detection and the borrowed temporary path work through C. */
static int test_container_input(void) {
    const char* path = "module_chain_container.ec3";
    static const uint8_t header[] = {
        0x1a, 0x45, 0xdf, 0xa3, 0x8b, 0x42, 0x82, 0x88, 'm','a','t','r','o','s','k','a',
        0x18, 0x53, 0x80, 0x67, 0xff,
        0x16, 0x54, 0xae, 0x6b, 0x90, 0xae, 0x8e, 0xd7, 0x81, 7, 0x83, 0x81, 2,
        0x86, 0x86, 'A','_','E','A','C','3',
        0x1f, 0x43, 0xb6, 0x75, 0xb1, 0xe7, 0x81, 0, 0xa3, 0xac, 0x87, 0, 0, 0x80
    };
    dekophony_input_selection selection = {0};
    dekophony_eac3_input* input = NULL;
    dekophony_eac3_scan* scan = NULL;
    const char* prepared = NULL;
    const uint8_t* data = NULL;
    size_t length = 0;
    uint64_t count = 0, index = 0;
    FILE* file = fopen(path, "wb");
    CHECK(file != NULL && fwrite(header, 1, sizeof(header), file) == sizeof(header));
    CHECK(fwrite(synthetic_joc_frame, 1, sizeof(synthetic_joc_frame), file) == sizeof(synthetic_joc_frame));
    CHECK(fclose(file) == 0);
    selection.track_id = 7;
    CHECK(dekophony_eac3_input_create_selected(path, &selection, NULL, &input) == DEKOPHONY_OK);
    CHECK(dekophony_eac3_input_check(input) == DEKOPHONY_OK && dekophony_eac3_input_needs_demux(input));
    CHECK(dekophony_eac3_input_prepare(input, &prepared, &count) == DEKOPHONY_OK && count == 1);
    CHECK(dekophony_eac3_scan_create(prepared, &scan) == DEKOPHONY_OK);
    CHECK(dekophony_eac3_scan_next(scan, &data, &length, &index) == DEKOPHONY_OK);
    CHECK(length == sizeof(synthetic_joc_frame) && memcmp(data, synthetic_joc_frame, length) == 0);
    dekophony_eac3_scan_destroy(scan);
    dekophony_eac3_input_destroy(input);
    CHECK(dekophony_eac3_input_create_selected(path, NULL, NULL, &input) == DEKOPHONY_OK);
    CHECK(dekophony_eac3_input_prepare(input, &prepared, &count) == DEKOPHONY_OK && count == 1);
    dekophony_eac3_input_destroy(input);
    selection.track_id = 1;
    CHECK(dekophony_eac3_input_create_selected(path, &selection, NULL, &input) == DEKOPHONY_OK);
    CHECK(dekophony_eac3_input_prepare(input, &prepared, &count) == DEKOPHONY_ERR_INPUT_FORMAT);
    CHECK(!prepared && !count);
    dekophony_eac3_input_destroy(input);
    CHECK(remove(path) == 0);
    return 0;
}

int main(void) {
    static float input[6 * 1536] = {0.25f, 0.0f, 0.0f, 0.125f};
    static double stereo[2 * 1536];
    dekophony_core_pcm_frame pcm = {sizeof(pcm), DEKOPHONY_CORE_PCM_ABI_VERSION,
        DEKOPHONY_CORE_PCM_51, 48000, 0, 1536, 6 * 1536, input};
    dekophony_eac3_decoder* decoder = NULL;
    dekophony_joc_rebuilder* session = NULL;
    dekophony_joc_output* first = NULL;
    dekophony_joc_output* next = NULL;
    dekophony_equal_power_renderer* renderer = NULL;
    const dekophony_object_frame* frame;
    uint8_t second[sizeof(synthetic_joc_frame)];
    size_t bytes = 0;

    CHECK(dekophony_eac3_abi_version() == DEKOPHONY_EAC3_ABI_VERSION);
    CHECK(test_container_input() == 0);
    CHECK(dekophony_eac3_create_default(&decoder) == DEKOPHONY_OK);
    CHECK(dekophony_eac3_check(decoder) == DEKOPHONY_OK);
    dekophony_eac3_destroy(decoder);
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
