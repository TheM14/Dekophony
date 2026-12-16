#pragma once

#include <memory>
#include <span>
#include <string_view>

#include "dekophony/speaker_renderer.h"

namespace dekophony::dolby_equal_power {

// This implementation's descriptors and channel names have static storage duration.
std::span<const speaker::Layout> layouts();
const speaker::Layout* find_layout(std::string_view name);

class Renderer final : public speaker::Renderer {
public:
    Renderer();
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    Status open(const speaker::Options& options) override;
    const speaker::Layout* layout() const override;
    std::uint32_t output_channels() const override;
    Status reset() override;
    Status render(const audio::ObjectAudioFrame& frame, std::vector<double>& output) override;
    Status render_view(const audio::ObjectAudioFrameView& frame, std::vector<double>& output) override;

    Status render_into(const audio::ObjectAudioFrameView& frame, std::span<double> interleaved);

private:
    Status process(const audio::ObjectAudioFrameView& frame, std::vector<double>* owned,
                   std::span<double> output);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dekophony::dolby_equal_power
