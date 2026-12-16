/* The public headers must stay valid C: this translation unit is compiled as C
 * and never linked, so it fails the build if a header stops being C-compatible. */
#include "dekophony_core.h"
#include "dekophony_stream.h"

int dekophony_header_c_probe(void) {
    dekophony_task_config task = {0};
    dekophony_stream_config stream = {0};
    dekophony_event_sink sink = {0};
    dekophony_event event = {0};
    dekophony_task_result result = {0};
    dekophony_emdf_info emdf = {0};
    dekophony_frame_params params = {0};
    (void)task;
    (void)stream;
    (void)sink;
    (void)event;
    (void)result;
    (void)emdf;
    (void)params;
    return (int)DEKOPHONY_FRAME_SAMPLES + (int)DEKOPHONY_STREAM_IN_CORE_PCM;
}
