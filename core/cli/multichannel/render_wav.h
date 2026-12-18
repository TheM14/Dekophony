#pragma once

#include <cstdint>
#include <iosfwd>
#include <string>

#include "dekophony_core.h"

namespace dekophony::cli {

void list_input_layouts();

// Reuse the CLI's render and output settings. A zero output rate means the
// original WAV rate. PCM reaches the stream directly, without an E-AC-3 task.
int render_wav(const dekophony_task_config& settings, const std::string& input_layout,
               std::uint32_t output_rate, bool dry_run, std::istream* pipe, bool raw_f32);

}  // namespace dekophony::cli
