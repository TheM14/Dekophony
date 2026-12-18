
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "foundation/status.h"
#include "dekophony_core.h"
#include "dekophony/atmos_master_exporter.h"
#include "dekophony/eac3_decoder.h"

namespace dekophony::task {

Status validate(const dekophony_task_config& raw, std::vector<dekophony_validation_issue>* issues,
                std::uint32_t* error_count, const decoder::Decoder& backend);

// Synchronous. Backend and its in-memory output stay in the caller’s C++ runtime.
Status run(const dekophony_task_config& raw, const dekophony_event_sink* sink, dekophony_task_result* out,
           decoder::Decoder& backend, atmos::Statistics* master_stats = nullptr,
           const dekophony_input_selection* selection = nullptr);

// Include master measurements in the full JSON report without changing the result layout.
Status result_to_json(const dekophony_task_result& result, std::string* out,
                      const atmos::Statistics* master_stats = nullptr);

}  // namespace dekophony::task
