
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "foundation/status.h"
#include "joc_core.h"
#include "joc/eac3_decoder.h"

namespace joc::task {

Status validate(const joc_task_config& raw, std::vector<joc_validation_issue>* issues,
                std::uint32_t* error_count, const decoder::Decoder& backend);

// Synchronous. Backend and its in-memory output stay in the caller’s C++ runtime.
Status run(const joc_task_config& raw, const joc_event_sink* sink, joc_task_result* out,
           decoder::Decoder& backend);

// Serialises the stable subset of the result (plan 22.2 / 33.5).
Status result_to_json(const joc_task_result& result, std::string* out);

}  // namespace joc::task
