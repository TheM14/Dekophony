/* The public headers must stay valid C: this translation unit is compiled as C
 * and never linked, so it fails the build if a header stops being C-compatible. */
#include "dekophony_eac3.h"
#include "dekophony_joc.h"
#include "dekophony_multichannel_pcm.h"
#include "dekophony_equal_power.h"
#include "dekophony_rosella.h"
#include "dekophony_atmos_master.h"
#include "dekophony_object_audio.h"
#include "dekophony_core.h"
#include "dekophony_stream.h"

int dekophony_header_c_probe(void) {
    dekophony_rosella_config rosella;
    dekophony_object_frame frame;
    dekophony_object_state state;
    dekophony_object_program program;
    dekophony_task_config task = {0};
    dekophony_stream_config stream = {0};
    dekophony_event_sink sink = {0};
    dekophony_event event = {0};
    dekophony_task_result result = {0};
    dekophony_emdf_info emdf = {0};
    dekophony_frame_params params = {0};
    dekophony_rosella_config_init(&rosella);
    dekophony_object_frame_init(&frame);
    dekophony_object_state_init(&state);
    dekophony_object_program_init(&program);
    (void)task;
    (void)stream;
    (void)sink;
    (void)event;
    (void)result;
    (void)emdf;
    (void)params;
    return (int)DEKOPHONY_FRAME_SAMPLES + (int)DEKOPHONY_STREAM_IN_CORE_PCM;
}
