/* A plain C host using the actual shared library. */
#include <stdio.h>

#include "dekophony_stream.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int test_borrowed_input(void) {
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

typedef struct receiver {
    dekophony_stream* renderer;
    int cancel;
    unsigned frames;
} receiver;

static int32_t DEKOPHONY_CALL receive(void* context, const dekophony_object_frame* frame) {
    receiver* dst = (receiver*)context;
    if (dst->cancel) { return DEKOPHONY_ERR_CANCELLED; }
    if (dekophony_object_frame_validate(frame) != DEKOPHONY_OK || frame->object_count != 2 ||
        frame->pts_samples != dst->frames * 1536u ||
        frame->frame_samples != (dst->frames == 0 ? 1536u : 7u) ||
        (frame->metadata != NULL) != (dst->frames == 0) ||
        frame->pcm_planar[frame->frame_samples] != 0.25f) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    ++dst->frames;
    return dekophony_stream_push_object_frame(dst->renderer, frame);
}

static int test_object_source(void) {
    dekophony_stream_config config = {0};
    dekophony_stream_buffer input = {0};
    dekophony_stream_status_info info = {0};
    dekophony_stream* source = NULL;
    receiver dst = {0};
    float pcm[1543 * 2] = {0};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_ABI_VERSION;
    config.input = DEKOPHONY_STREAM_IN_OBJECT_FRAME;
    config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    config.speaker_layout_name = "2.0";
    CHECK(dekophony_stream_create(&config, &dst.renderer) == DEKOPHONY_OK);
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.output = DEKOPHONY_STREAM_OUT_OBJECT_FRAME;
    CHECK(dekophony_stream_create(&config, &source) == DEKOPHONY_ERR_INVALID_CONFIG);
    CHECK(dekophony_stream_create_object_source(&config, receive, &dst, &source) == DEKOPHONY_OK);

    pcm[0] = pcm[1536 * 2] = 0.25f;
    input.struct_size = sizeof(input);
    input.struct_version = DEKOPHONY_ABI_VERSION;
    input.kind = config.input;
    input.sample_count = 1543;
    input.channels = 2;
    input.sample_rate = 48000;
    input.pcm = pcm;
    dst.cancel = 1;
    CHECK(dekophony_stream_push(source, &input, NULL, NULL) == DEKOPHONY_ERR_CANCELLED);
    CHECK(dekophony_stream_flush(source) == DEKOPHONY_ERR_STATE);
    CHECK(dekophony_stream_reset(source) == DEKOPHONY_OK);
    dst.cancel = 0;
    CHECK(dekophony_stream_push(source, &input, NULL, NULL) == DEKOPHONY_OK);
    CHECK(dst.frames == 1);
    CHECK(dekophony_stream_flush(source) == DEKOPHONY_OK && dst.frames == 2);
    info.struct_size = sizeof(info);
    CHECK(dekophony_stream_status(source, &info) == DEKOPHONY_OK);
    CHECK(info.samples_out == 1543 && !info.output_channels && !info.buffered_samples);
    CHECK(dekophony_stream_status(dst.renderer, &info) == DEKOPHONY_OK);
    CHECK(info.samples_in == 1543 && info.output_channels == 2 && info.buffered_samples == 1543);
    CHECK(dekophony_stream_destroy(source) == DEKOPHONY_OK);
    CHECK(dekophony_stream_destroy(dst.renderer) == DEKOPHONY_OK);
    return 0;
}

int main(void) {
    return test_borrowed_input() || test_object_source();
}
