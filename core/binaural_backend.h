#pragma once

#include <memory>
#include <span>
#include <string>

#include "dekophony/binaural_renderer.h"
#include "dekophony/object_audio_abi.h"
#include "dekophony_rosella.h"

namespace dekophony::binaural_backend {

// Only this adapter knows the renderer DLL. The output handle can move
// through the file writer queue without copying any stereo samples.
class Output {
public:
    std::span<const double> samples() const;

private:
    friend class Renderer;
    struct Release {
        void operator()(dekophony_rosella_pcm* pcm) const { dekophony_rosella_pcm_destroy(pcm); }
    };
    std::unique_ptr<dekophony_rosella_pcm, Release> pcm_;
    bool prepare();
};

class Renderer {
public:
    Status open(const std::string& model_path, std::uint32_t profile, std::uint32_t filterbank,
                double tail_seconds, std::string* summary = nullptr);
    Status render(const audio::ObjectAudioFrameView& frame, Output& output);
    Status render_frame(const dekophony_object_frame& frame, Output& output);
    Status finish(Output& output);
    Status reset();
    binaural::Stats stats() const;

private:
    struct Release {
        void operator()(dekophony_rosella_renderer* renderer) const { dekophony_rosella_destroy(renderer); }
    };
    std::unique_ptr<dekophony_rosella_renderer, Release> renderer_;
    audio::abi::FrameWriter writer_;
};

}  // namespace dekophony::binaural_backend
