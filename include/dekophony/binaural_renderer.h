#pragma once

#include <cstdint>
#include <vector>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::binaural {

struct Stats {
    std::uint64_t input_samples = 0;  // per channel
    std::uint64_t metadata_updates = 0;
    std::uint64_t transitions = 0;
    std::uint32_t latency_samples = 0;  // compensated by the renderer
};

// One instance per programme. Consume consecutive object frames starting at
// PTS 0. Each call replaces stereo with the available 48 kHz L,R pairs, which
// can be empty while buffering. Drain once at EOF. Reset before reusing.
class Renderer {
public:
    virtual ~Renderer() = default;
    virtual Status render(const audio::ObjectAudioFrame& frame, std::vector<double>& stereo) = 0;
    virtual Status finish(std::vector<double>& stereo) = 0;
    virtual Status reset() = 0;
    virtual Stats stats() const = 0;

    // Existing third-party implementations can continue to override render().
    // Override this as well to consume borrowed PCM directly.
    virtual Status render_view(const audio::ObjectAudioFrameView& frame, std::vector<double>& output) {
        return render(audio::copy_frame(frame), output);
    }
};

}  // namespace dekophony::binaural
