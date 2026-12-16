#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "joc/object_audio.h"
#include "joc/status.h"

namespace joc::speaker {

// Descriptors and channel names have static storage duration. Channels are
// listed in interleaved output order, including LFE when the layout has one.
struct Layout {
    std::string_view name;
    std::span<const char* const> channels;
};

std::span<const Layout> layouts();
const Layout* find_layout(std::string_view name);

struct Options {
    std::string layout;
    // Replaces the frame's object_delay_samples when set. Zero is explicit.
    std::optional<std::uint32_t> metadata_offset;
    std::optional<audio::ProgramTrim> initial_trim;
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    Status open(const Options& options);
    const Layout* layout() const;
    std::uint32_t output_channels() const;
    Status reset();  // restore the initial trim and restart the sample clock

    // PTS starts at zero and advances by frame_samples. On success, replace
    // output with frame_samples x output_channels() interleaved float64 PCM.
    Status render(const audio::ObjectAudioFrame& frame, std::vector<double>& output);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace joc::speaker
