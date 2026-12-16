#pragma once

#include <memory>
#include <string_view>

#include "dekophony/speaker_renderer.h"

namespace dekophony::speaker_backend {

bool supports_layout(std::string_view name);
Status create(const speaker::Options& options, std::unique_ptr<speaker::Renderer>& session);

}  // namespace dekophony::speaker_backend
