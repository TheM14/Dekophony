#pragma once

#include <memory>
#include <string_view>

#include "dekophony/speaker_renderer.h"
#include "dekophony_object_audio.h"

namespace dekophony::speaker_backend {

class Renderer : public speaker::Renderer {
public:
    virtual Status render_frame(const dekophony_object_frame& frame, std::vector<double>& out) = 0;
};

bool supports_layout(std::string_view name);
Status create(const speaker::Options& options, std::unique_ptr<Renderer>& session);

}  // namespace dekophony::speaker_backend
