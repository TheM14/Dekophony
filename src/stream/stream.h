#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "binaural/jochrtf_runtime.h"
#include "joc/rebuilder.h"
#include "foundation/status.h"
#include "hrtf/rosella_renderer.h"
#include "joc_core.h"
#include "joc_stream.h"
#include "oamd/oamd_parser.h"
#include "speaker/speaker_step.h"
#include "virtual_speaker/virtual_speaker.h"

namespace joc::stream {

struct Config {
    std::uint32_t input = JOC_STREAM_IN_EAC3;
    std::uint32_t output = JOC_STREAM_OUT_PCM_OBJECTS16;
    std::string layout;
    std::uint32_t metadata_offset = 1473;
    std::uint32_t binaural_mode = JOC_BINAURAL_MID;
    std::string hrtf_path;
    std::string kernels_path;
    double tail_seconds = 5.0;
    std::uint32_t object_delay_samples = 1473;
    double gain_db = 0.0;
    std::uint32_t native_threads = 0;
    // Binaural inputs of joc_task_config: a Rosella model wins over hrtf_path
    // (.jochrtf).
    std::string personalized_headphone_path;
    std::uint32_t jochrtf_room = 1;
    std::string pcm_layout;
    // Filterbank of the Rosella path; the other binaural inputs ignore it.
    std::uint32_t rosella_filterbank = JOC_ROSELLA_FILTERBANK_PUBLIC;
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
    ~Stream();

    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    Status create(const Config& config);
    Status push_eac3(const std::uint8_t* data, std::size_t size, std::size_t* consumed);
    Status push_bed(const float* interleaved, std::size_t samples, std::uint32_t channels,
                    std::size_t* consumed);
    Status push_objects16(const float* planar16, std::size_t samples, std::size_t* consumed);
    Status push_pcm_layout(const float* interleaved, std::size_t samples, std::uint32_t channels,
                           std::size_t* consumed);
    Status pull(float* destination, std::size_t capacity_samples, std::size_t* produced);
    Status flush();
    Status reset();

    const Info& info() const { return info_; }
    // Per-channel sample count, not the interleaved float count.  The Rosella
    // runtime renders in its own chunk size, so its output waits in a FIFO before
    // it is released one frame at a time; those samples are rendered and unpulled
    // as well, so the reported backlog has to include them.
    std::size_t buffered_samples() const {
        return output_channels_ != 0u
                   ? (output_.size() - read_offset_) / output_channels_ + rosella_pending_samples()
                   : 0u;
    }

    // Cap on rendered samples that have not been pulled.  A push renders what it
    // makes ready, so a caller that feeds faster than it pulls renders ahead.
    static constexpr std::size_t kMaxRenderAheadSamples = 16384;

private:
    // `drain_all` ignores kMaxRenderAheadSamples and renders every ready frame.
    Status process_ready_frames(bool drain_all);
    Status process_pcm_layout_frames(bool drain_all);
    Status render_objects16(const std::vector<float>& objects16);
    Status render_rosella_objects16(const std::vector<float>& objects16);
    // Moves at most `limit` rendered stereo samples per channel out of the FIFO
    // into output_, oldest sample first.
    void release_rosella_output(std::size_t limit);
    std::size_t rosella_pending_samples() const {
        return rosella_ready_ ? (rosella_pending_.size() - rosella_read_offset_) / 2u : 0u;
    }
    void reset_state();
    // 声明的 bed 布局只在首帧解析一次：bed 声道在 OAMD 里没有位置字段，方位由布局
    // 给出；流式路径和文件任务走同一套 SpeakerStep/双耳运行时，所以这里也要下发。
    void apply_bed_positions(const audio::ProgramState& program);
    // Drops the bed samples that have already been rendered, keeping the rest.
    void compact_bed_pending();
    // Renders the queued objects16 frames, bounded by kMaxRenderAheadSamples.
    Status process_objects16_frames(bool drain_all);

    Config config_;
    Info info_;
    std::unique_ptr<rebuild::Rebuilder> rebuilder_;
    audio::CorePcmFrame core_pcm_;
    audio::ObjectAudioFrame rebuilt_;
    std::optional<oamd::OamdUpdate> pending_metadata_;
    std::uint32_t bed_input_channels_ = 0;
    std::vector<float> bed_pending_;
    std::size_t bed_read_offset_ = 0;
    virtual_speaker::Input pcm_input_;
    oamd::OamdUpdate fixed_update_{};
    bool has_fixed_update_ = false;
    std::vector<float> objects_pending_;
    std::size_t objects_read_offset_ = 0;
    std::vector<float> objects_frame_;
    std::vector<float> output_;
    std::size_t read_offset_ = 0;
    std::uint32_t output_channels_ = 0;

    speaker::SpeakerStep speaker_;
    binaural::JochrtfRuntime binaural_;
    hrtf::RosellaRuntime rosella_;
    std::vector<double> rosella_pending_;
    std::size_t rosella_read_offset_ = 0;
    std::vector<double> produced_;
    bool speaker_enabled_ = false;
    bool binaural_enabled_ = false;
    bool binaural_ready_ = false;
    bool bed_positions_ready_ = false;
    bool rosella_ready_ = false;
};

}  // namespace joc::stream
