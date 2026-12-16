/* A plain C host using the actual shared library. */
#include <stdio.h>

#include "dekophony_stream.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

int main(void) {
    dekophony_stream_config config = {0};
    dekophony_stream* stream = NULL;
    dekophony_stream_buffer output = {0};
    dekophony_object_frame frame;
    dekophony_object_scene scene = {0};
    dekophony_object_state state;
    dekophony_object_timing timing = {0};
    const uint8_t kind = DEKOPHONY_OBJECT_DYNAMIC;
    float planes[2 * 37] = {0};
    float stereo[2 * 74] = {0};
    uint32_t count = 0;

    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_ABI_VERSION;
    config.input = DEKOPHONY_STREAM_IN_OBJECT_FRAME;
    config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    config.speaker_layout_name = "2.0";
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_OK);

    dekophony_object_state_init(&state);
    state.qx = 0; /* hard left */
    scene.object_count = scene.block_count = 1;
    scene.object_kinds = &kind;
    scene.blocks = &timing;
    scene.state_count = 1;
    scene.states = &state;
    dekophony_object_frame_init(&frame);
    frame.frame_samples = 37;
    frame.object_count = 1;
    frame.pcm_count = 74;
    frame.pcm_planar = planes;
    planes[37] = 0.25f;
    frame.metadata = &scene;
    ++frame.abi_version;
    CHECK(dekophony_stream_push_object_frame(stream, &frame) == DEKOPHONY_ERR_NOT_SUPPORTED);
    --frame.abi_version;
    CHECK(dekophony_stream_push_object_frame(stream, &frame) == DEKOPHONY_OK);
    CHECK(dekophony_stream_push_object_frame(stream, &frame) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    frame.pts_samples = 37;
    frame.metadata = NULL; /* carry the previous position across a short frame */
    planes[37] = -0.5f;
    CHECK(dekophony_stream_push_object_frame(stream, &frame) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);
    CHECK(dekophony_stream_push_object_frame(stream, &frame) == DEKOPHONY_ERR_STATE);
    output.struct_size = sizeof(output);
    output.struct_version = DEKOPHONY_ABI_VERSION;
    output.sample_count = 74;
    output.out_pcm = stereo;
    CHECK(dekophony_stream_pull(stream, &output, &count) == DEKOPHONY_OK);
    CHECK(count == 74 && stereo[0] == 0.25f && stereo[1] == 0.0f);
    CHECK(stereo[74] == -0.5f && stereo[75] == 0.0f);
    CHECK(dekophony_stream_destroy(stream) == DEKOPHONY_OK);
    return 0;
}
