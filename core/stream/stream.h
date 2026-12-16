#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dekophony_multichannel_pcm.h"
#include "dekophony/object_audio_abi.h"
#include "dekophony/rebuilder.h"
#include "foundation/status.h"
#include "binaural_backend.h"
#include "dekophony_core.h"
#include "dekophony_stream.h"
#include "dekophony/speaker_renderer.h"

namespace dekophony::stream {

struct Config {
    std::uint32_t input = DEKOPHONY_STREAM_IN_EAC3;
    std::uint32_t output = DEKOPHONY_STREAM_OUT_PCM_OBJECTS16;
    std::string layout;
    std::uint32_t metadata_offset = 1473;
    std::uint32_t binaural_mode = DEKOPHONY_BINAURAL_MID;
    double tail_seconds = 5.0;
    std::uint32_t object_delay_samples = 1473;
    double gain_db = 0.0;
    std::uint32_t native_threads = 0;
    std::string personalized_headphone_path;
    std::string pcm_layout;
    std::function<Status(const audio::ObjectAudioFrameView&)> object_sink;
    std::uint32_t rosella_filterbank = DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC;
};

struct Info {
    std::uint64_t frames_in = 0;
    std::uint64_t frames_out = 0;
    std::uint64_t samples_in = 0;
    std::uint64_t samples_out = 0;
    std::uint64_t bytes_in = 0;
    std::uint64_t oamd_payloads = 0;
    std::uint64_t oamd_transitions = 0;
    std::uint64_t missing_joc_frames = 0;
    // Audio frames whose ID14 payload ended inside joc_data; they render as
    // invalid frames and hold the previous matrices.
    std::uint64_t truncated_joc_frames = 0;
    std::uint64_t objects_clamped_frames = 0;
    // Audio frames whose syncframe held more than one top-level JOC container and
    // were decoded from the single one that carries a complete joc() payload.
    std::uint64_t extra_container_frames = 0;
    // Audio frames whose extra-pair identity disagreed across layers (spec 11.2
    // checks 1 and 2).  The identity is metadata only, so these still render.
    std::uint64_t chanmap_pair_mismatch_frames = 0;
    std::uint64_t bed_mask_mismatch_frames = 0;
    std::uint32_t output_channels = 0;
    std::uint32_t ended = 0;
};

class Stream {
public:
    Stream() = default;

    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    Status create(const Config& config);
    Status push_eac3(const std::uint8_t* data, std::size_t size, std::size_t* consumed);
    Status push_core_pcm(const float* interleaved, std::size_t samples, std::uint32_t channels,
                         std::size_t* consumed);
    Status push_object_frame(const audio::ObjectAudioFrameView& frame);
    Status push_objects16(const float* planar16, std::size_t samples, std::size_t* consumed);
    Status push_pcm_layout(const float* interleaved, std::size_t samples, std::uint32_t channels,
                           std::size_t* consumed);
    Status pull(float* destination, std::size_t capacity_samples, std::size_t* produced);
    Status flush();
    Status reset();

    const Info& info() const { return info_; }
    // Include stereo already rendered but still waiting in the FIFO.
    std::size_t buffered_samples() const {
        return output_channels_ != 0u
                   ? (output_.size() - read_offset_) / output_channels_ + binaural_pending_samples()
                   : 0u;
    }

    // Cap on rendered samples that have not been pulled.  A push renders what it
    // makes ready, so a caller that feeds faster than it pulls renders ahead.
    static constexpr std::size_t kMaxRenderAheadSamples = 16384;

private:
    // `drain_all` ignores kMaxRenderAheadSamples and renders every ready frame.
    Status process_ready_frames(bool drain_all);
    Status process_pcm_layout_frames(bool drain_all);
    Status render_object_frame(audio::ObjectAudioFrameView frame);
    // Moves at most `limit` rendered stereo samples per channel out of the FIFO
    // into output_, oldest sample first.
    void release_binaural_output(std::size_t limit);
    std::size_t binaural_pending_samples() const {
        return headphones_ ? (binaural_pending_.size() - binaural_read_offset_) / 2u : 0u;
    }
    void reset_state();
    // Drops the interleaved core PCM already consumed by the rebuilder.
    void compact_core_pcm();
    // Renders the queued objects16 frames, bounded by kMaxRenderAheadSamples.
    Status process_objects16_frames(bool drain_all);

    Config config_;
    bool sink_failed_ = false;
    Info info_;
    std::unique_ptr<rebuild::Rebuilder> rebuilder_;
    audio::CorePcmFrame core_pcm_;
    audio::ObjectAudioFrame object_frame_;
    std::uint32_t core_input_channels_ = 0;
    std::vector<float> pending_core_pcm_;
    std::size_t core_read_offset_ = 0;
    std::unique_ptr<dekophony_pcm_source, decltype(&dekophony_multichannel_pcm_destroy)>
        pcm_input_{nullptr, dekophony_multichannel_pcm_destroy};
    std::uint32_t pcm_channels_ = 0;
    audio::abi::FrameReader pcm_reader_;
    std::vector<float> pending_objects16_;
    std::size_t objects16_read_offset_ = 0;
    std::vector<float> padded_planes_;  // Scratch for short frames and fixed-width output.
    std::vector<float> output_;
    std::size_t read_offset_ = 0;
    std::uint32_t output_channels_ = 0;

    std::unique_ptr<speaker::Renderer> speaker_;
    std::unique_ptr<binaural_backend::Renderer> headphones_;
    binaural_backend::Output stereo_;
    std::vector<double> binaural_pending_;
    std::size_t binaural_read_offset_ = 0;
    std::vector<double> rendered_pcm_;
};

}  // namespace dekophony::stream
