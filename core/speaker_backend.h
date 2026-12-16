#pragma once

#include <memory>
#include <string_view>

#include "dekophony/speaker_renderer.h"
#include "dekophony_equal_power.h"

namespace dekophony::speaker_backend {

class Renderer {
public:
    Status open(const speaker::Options& options);
    std::uint32_t output_channels() const { return channels_; }
    Status reset();
    Status render_frame(const dekophony_object_frame& frame, std::vector<double>& out);

private:
    std::uint32_t channels_ = 0;
    std::unique_ptr<dekophony_equal_power_renderer, decltype(&dekophony_equal_power_destroy)>
        renderer_{nullptr, dekophony_equal_power_destroy};
};

bool supports_layout(std::string_view name);
Status create(const speaker::Options& options, std::unique_ptr<Renderer>& session);

}  // namespace dekophony::speaker_backend
