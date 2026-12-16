// Private scene-to-gain processing for the public speaker renderer.

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "eac3joc_core.h"
#include "foundation/status.h"
#include "dekophony/object_audio.h"
#include "speaker_layout_lookup.h"
#include "speaker_trim.h"

namespace dekophony::dolby_equal_power {

// One metadata target matrix: object_count x layout channel_count in the
// renderer's internal channel order, before the ramp/timing stage.
struct MetadataTargets {
    std::uint32_t object_count = 0;
    std::uint32_t channel_count = 0;
    std::vector<double> values;  // object major

    double at(std::uint32_t object, std::uint32_t channel) const {
        return values[static_cast<std::size_t>(object) * channel_count + channel];
    }
};

// Computes the metadata target matrix of one block of a parsed frame without
// touching renderer state: the reference's _init_meta validation plus
// _block_targets.  ``trim`` carries the current programme trim (bypass flags),
// ``controls`` the derived per-layout controls, ``size_budget`` the priority
// budget (0 means unlimited, the production value).
Status metadata_block_targets(const LayoutInfo& layout, const audio::Scene& scene,
                              std::uint32_t block_index,
                              const ejoc_speaker_controls& controls,
                              const audio::ProgramTrim* trim, std::uint32_t size_budget,
                              MetadataTargets* out);

// Stateful renderer for the full scene. PCM planes and the metadata state
// share the object source's sample clock.
class SceneRenderer {
public:
    SceneRenderer();
    ~SceneRenderer();
    SceneRenderer(SceneRenderer&&) noexcept;
    SceneRenderer& operator=(SceneRenderer&&) noexcept;
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    // Binds the target layout.  Must be called once before process_frame().
    Status configure(const LayoutInfo& layout);

    // Drops the ramp, schedule and metadata state (the layout stays bound).
    Status reset();

    bool configured() const;
    // True once a metadata frame has been accepted (the reference's _meta_mode).
    bool engaged() const;

    const char* last_error() const;

    Status process_frame(const audio::ObjectAudioFrameView& frame, std::uint32_t metadata_offset,
                         const ejoc_speaker_controls& controls, const audio::ProgramTrim* trim,
                         std::uint32_t size_budget, double* output_interleaved);

    // Computes the target matrix of one block of ``scene`` into ``out`` using a
    // scratch context; unlike metadata_block_targets() this validates through
    // the renderer's own state-independent path.
    Status block_targets(const audio::Scene& scene, std::uint32_t block_index,
                         const ejoc_speaker_controls& controls, const audio::ProgramTrim* trim,
                         std::uint32_t size_budget, MetadataTargets* out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dekophony::dolby_equal_power
