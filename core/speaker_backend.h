#pragma once

#include <memory>
#include <string_view>
#include <utility>

#include "dekophony/dolby_equal_power_speaker.h"
#include "dekophony/speaker_renderer.h"

namespace dekophony::speaker_backend {

// File validation and both rendering entry points must select the same backend.
inline bool supports_layout(std::string_view name) {
    return dolby_equal_power::find_layout(name) != nullptr;
}

inline Status create(const speaker::Options& options, std::unique_ptr<speaker::Renderer>& session) {
    auto candidate = std::make_unique<dolby_equal_power::Renderer>();
    auto status = candidate->open(options);
    if (status.ok()) { session = std::move(candidate); }
    return status;
}

}  // namespace dekophony::speaker_backend
