#pragma once

#include <memory>
#include <span>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::rebuild {

struct Options {
    double gain_db = 0;
    std::uint32_t native_threads = 0;  // Includes the caller. 0 selects 1, maximum 15.
    std::uint32_t object_delay_samples = 1473;
    std::uint64_t frame_limit = 0;  // zero means the entire stream
    // Legacy file tasks use the initial phase flag even if a later ID14
    // changes it without changing the PCM layout. Streams follow each frame.
    bool lock_initial_phase = false;
};

struct Statistics {
    std::uint64_t frames = 0;
    std::uint64_t oamd_payloads = 0;
    std::uint64_t missing_joc_frames = 0;
    std::uint64_t truncated_joc_frames = 0;
    std::uint64_t objects_clamped_frames = 0;
    std::uint64_t bad_parameter_band_frames = 0;
    std::uint64_t bad_offset_ts_frames = 0;
    std::uint64_t trailing_data_frames = 0;
    std::uint64_t extra_container_frames = 0;
    std::uint64_t chanmap_pair_mismatch_frames = 0;
    std::uint64_t bed_mask_mismatch_frames = 0;
    std::uint32_t last_object_count = 0;
    double last_clipgain = 0;
};

// Feed original syncframes (including dependent streams) in byte order.
// Each ready group consumes exactly one corresponding core PCM frame.
class Rebuilder {
public:
    Rebuilder();
    ~Rebuilder();
    Rebuilder(const Rebuilder&) = delete;
    Rebuilder& operator=(const Rebuilder&) = delete;

    Status open(const Options& options = {});
    Status push_metadata(std::span<const std::uint8_t> elementary_bytes);
    Status finish_metadata();
    audio::CoreLayout layout() const;
    bool ready() const;
    Status rebuild(const audio::CorePcmFrame& pcm, audio::ObjectAudioFrame& output);
    Status rebuild_view(const audio::CorePcmView& pcm, audio::ObjectAudioFrame& output);
    const Statistics& stats() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace dekophony::rebuild
