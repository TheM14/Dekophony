// The same headers under C++: aggregate initialisation, enum values and the
// function declarations must all be usable from a C++ translation unit.
#include "dekophony_core.h"
#include "dekophony_stream.h"

namespace {

int probe() {
    dekophony_task_config task{};
    task.struct_size = sizeof(task);
    task.operation = DEKOPHONY_OP_BINAURAL;
    task.binaural_mode = DEKOPHONY_BINAURAL_MID;
    dekophony_stream_config stream{};
    stream.struct_size = sizeof(stream);
    stream.input = DEKOPHONY_STREAM_IN_CORE_PCM;
    stream.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    dekophony_stream_buffer buffer{};
    buffer.struct_size = sizeof(buffer);
    dekophony_stream_status_info status{};
    status.struct_size = sizeof(status);
    dekophony_error (*create)(const dekophony_stream_config*, dekophony_stream**) = &dekophony_stream_create;
    dekophony_error (*execute)(const dekophony_task_config*, const dekophony_event_sink*, dekophony_task_result*) =
        &dekophony_task_execute;
    return static_cast<int>(task.operation) + static_cast<int>(stream.output) +
           static_cast<int>(DEKOPHONY_TIMESLOTS) + (create != nullptr ? 1 : 0) +
           (execute != nullptr ? 1 : 0);
}

}  // namespace

int dekophony_header_cpp_probe() { return probe(); }
