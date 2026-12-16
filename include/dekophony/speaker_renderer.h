#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::speaker {

// Channel names are in interleaved PCM order, including LFE when present.
// The renderer owns the descriptor and the storage referenced by its views.
struct Layout {
    std::string_view name;
    std::span<const char* const> channels;
};

struct Options {
    std::string layout;  // Name interpreted by the selected implementation.
    // Replaces the frame's object_delay_samples when set. Zero is explicit.
    std::optional<std::uint32_t> metadata_offset;
    std::optional<audio::ProgramTrim> initial_trim;
};

// One programme per instance. An implementation chooses its supported layouts
// and panning law. No particular codec, channel count or speaker geometry is required.
class Renderer {
public:
    virtual ~Renderer() = default;

    // Open starts the sample clock at zero. A failed open preserves the session.
    virtual Status open(const Options& options) = 0;
    // The descriptor is valid until the next successful open or destruction.
    // Before opening, return nullptr and zero respectively.
    virtual const Layout* layout() const = 0;
    virtual std::uint32_t output_channels() const = 0;
    virtual Status reset() = 0;  // Keep the layout and restore the initial state.

    // PTS starts at zero and advances by frame_samples. On success replace
    // output with frame_samples x output_channels() interleaved float64 PCM.
    virtual Status render(const audio::ObjectAudioFrame& frame, std::vector<double>& output) = 0;

    // Existing third-party implementations can continue to override render().
    // Override this as well to consume borrowed PCM directly.
    virtual Status render_view(const audio::ObjectAudioFrameView& frame, std::vector<double>& output) {
        return render(audio::copy_frame(frame), output);
    }
};

}  // namespace dekophony::speaker
