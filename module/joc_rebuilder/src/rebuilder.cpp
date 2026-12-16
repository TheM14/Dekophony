#include "dekophony/rebuilder.h"

#include <cmath>
#include <deque>
#include <utility>

#include "dekophony/eac3_reader.h"
#include "foundation/stages.h"
#include "bitstream/joc_parser.h"
#include "kernel_adapter.h"

namespace dekophony::rebuild {
namespace {

static_assert(audio::kFrameSamples == DEKOPHONY_FRAME_SAMPLES);
constexpr auto kSamples = audio::kFrameSamples;

struct Group {
    std::optional<std::uint64_t> audio_frame_index;
    eac3::Frame core{};
    bool has_core = false;
    bool dependent = false;
    bool has_map = false;
    std::uint16_t chanmap = 0;
    std::vector<oamd::BedAssignment> assignments;
    std::unique_ptr<dekophony_frame_params> params;
    std::optional<audio::Scene> scene;
    std::int64_t outer_offset = 0;

    Status append(eac3::Frame frame, Statistics& stats) {
        audio_frame_index = frame.audio_frame_index;
        if (frame.codec == 0u || frame.strmtyp == 0u) {
            // Only keep the header across pushes to FrameReader.
            core = frame;
            core.data = nullptr;
            core.size = 0;
            has_core = true;
        } else {
            dependent = true;
            if (frame.has_chanmap) {
                has_map = true;
                chanmap = frame.chanmap;
            }
        }

        bool present = false, extra = false;
        emdf::Container container;
        Status status = dekophony::joc::find_joc_emdf(frame.data, frame.size, &container, &present, &extra);
        if (!status.ok() || !present) { return status; }
        if (extra) { ++stats.extra_container_frames; }

        params = std::make_unique<dekophony_frame_params>();
        status = dekophony::joc::parse_joc_container(frame.data, frame.size, container, params.get(), nullptr);
        if (!status.ok()) { return status; }
        scene.reset();
        assignments.clear();
        outer_offset = 0;
        if (const auto* payload = container.find(dekophony::joc::kIdOamd)) {
            std::vector<std::uint8_t> bytes;
            status = emdf::extract_payload_bytes(frame.data, frame.size, *payload, &bytes);
            if (!status.ok()) { return status; }
            oamd::OamdUpdate update;
            status = oamd::parse_id11_state(bytes.data(), bytes.size(), &update);
            if (!status.ok()) { return status; }
            scene = std::move(update.frame_state);
            outer_offset = payload->sample_offset;
            status = oamd::parse_id11_bed_assignments(bytes.data(), bytes.size(), &assignments);
            if (!status.ok()) { return status; }
            ++stats.oamd_payloads;
        }
        return Status::success();
    }
};

Status closed() {
    return Status::fail(DEKOPHONY_ERR_STATE, "joc", "rebuilder is not open");
}

}  // namespace

struct Rebuilder::State {
    ejoc_renderer_handle kernel = ejoc_renderer_create();
    Options options;
    float gain = 1.0f;
    eac3::FrameReader reader;
    Group pending;
    std::deque<Group> groups;
    dekophony::joc::BedPlan plan;
    std::uint8_t config = 0;
    std::vector<float> lanes, lfe;
    Statistics stats;
    bool finished = false;
    Status failure;

    ~State() { if (kernel) { ejoc_renderer_destroy(kernel); } }

    Status seal() {
        if (!pending.audio_frame_index) { return Status::success(); }
        auto& g = pending;
        const auto* core = g.has_core ? &g.core : nullptr;
        if (!g.params) {
            ++stats.missing_joc_frames;
        } else {
            const auto& p = *g.params;
            if (p.objects_clamped) { ++stats.objects_clamped_frames; }
            switch (p.status) {
            case DEKOPHONY_FRAME_STATUS_OK: {
                // Wait for the complete group. In particular a leading partial
                // ID14 cannot decide how many PCM channels the decoder must supply.
                dekophony::joc::CrossLayerNotes notes;
                std::string error;
                auto status = dekophony::joc::check_cross_layer(
                    p, core, g.has_core, g.dependent, g.has_map, g.chanmap,
                    g.assignments.empty() ? nullptr : &g.assignments, &error, &notes);
                if (!status.ok()) { return status; }
                if (notes.chanmap_pair_mismatch) { ++stats.chanmap_pair_mismatch_frames; }
                if (notes.bed_mask_mismatch) { ++stats.bed_mask_mismatch_frames; }
                dekophony::joc::BedPlan current;
                status = dekophony::joc::compute_bed_plan(core, g.has_core, g.dependent, g.has_map,
                                               g.chanmap, p.dmx_config_idx, &current);
                if (!status.ok()) { return status; }
                if (plan.channels && current.layout != plan.layout) {
                    return Status::fail(DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT, "eac3",
                                        "core PCM layout changed within a stream");
                }
                if (!plan.channels) {
                    plan = current;
                    config = p.dmx_config_idx;
                }
                break;
            }
            case DEKOPHONY_FRAME_STATUS_TRUNCATED: ++stats.truncated_joc_frames; break;
            case DEKOPHONY_FRAME_STATUS_BAD_PARAMETER_BAND: ++stats.bad_parameter_band_frames; break;
            case DEKOPHONY_FRAME_STATUS_BAD_OFFSET_TS: ++stats.bad_offset_ts_frames; break;
            case DEKOPHONY_FRAME_STATUS_TRAILING_DATA: ++stats.trailing_data_frames; break;
            default: break;
            }
        }
        groups.push_back(std::move(pending));
        pending = Group{};
        return Status::success();
    }

    Status parse() {
        for (;;) {
            eac3::Frame frame;
            auto result = reader.next(&frame);
            if (result == eac3::FrameReader::Next::Fail) {
                return Status::fail(reader.error(), stage::kEac3, reader.error_message());
            }
            if (result == eac3::FrameReader::Next::End) {
                return finished ? seal() : Status::success();
            }
            if (pending.audio_frame_index && *pending.audio_frame_index != frame.audio_frame_index) {
                const auto status = seal();
                if (!status.ok()) { return status; }
                if (options.frame_limit && stats.frames + groups.size() >= options.frame_limit &&
                    plan.channels) {
                    finished = true;
                    return Status::success();
                }
            }
            const auto status = pending.append(frame, stats);
            if (!status.ok()) { return status; }
        }
    }
};

Rebuilder::Rebuilder() = default;
Rebuilder::~Rebuilder() = default;

Status Rebuilder::open(const Options& options) {
    state_.reset();
    if (!std::isfinite(options.gain_db) || std::abs(options.gain_db) > 200.0) {
        return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "joc", "invalid gain_db");
    }
    auto state = std::make_unique<State>();
    if (!state->kernel) {
        return Status::fail(DEKOPHONY_ERR_OUT_OF_MEMORY, "joc", "cannot create the JOC kernel");
    }
    if (options.native_threads &&
        ejoc_renderer_set_threads(state->kernel, options.native_threads) != 0) {
        return Status::fail(DEKOPHONY_ERR_RENDER_FAILED, "joc", ejoc_renderer_last_error(state->kernel));
    }
    state->gain = static_cast<float>(std::pow(10.0, options.gain_db / 20.0));
    state->options = options;
    state_ = std::move(state);
    return Status::success();
}

Status Rebuilder::push_metadata(std::span<const std::uint8_t> bytes) {
    if (!state_) { return closed(); }
    auto& s = *state_;
    if (!s.failure.ok()) { return s.failure; }
    if (s.finished) {
        return Status::fail(DEKOPHONY_ERR_STATE, "joc", "metadata input has ended");
    }
    s.reader.push(bytes.data(), bytes.size());
    s.failure = s.parse();
    return s.failure;
}

Status Rebuilder::finish_metadata() {
    if (!state_) { return closed(); }
    auto& s = *state_;
    if (s.finished || !s.failure.ok()) { return s.failure; }
    s.reader.finish();
    s.finished = true;
    s.failure = s.parse();
    if (s.failure.ok() && !s.plan.channels && !s.groups.empty()) {
        s.failure = Status::fail(DEKOPHONY_ERR_EMDF_TRANSPORT, "emdf",
                                 "no_contiguous_joc_container: no complete JOC frame");
    }
    return s.failure;
}

audio::CoreLayout Rebuilder::layout() const {
    return state_ ? state_->plan.layout : audio::CoreLayout::Unknown;
}

bool Rebuilder::ready() const {
    return state_ && state_->failure.ok() && state_->plan.channels && !state_->groups.empty() &&
           (!state_->options.frame_limit || state_->stats.frames < state_->options.frame_limit);
}

const Statistics& Rebuilder::stats() const {
    static const Statistics empty{};
    return state_ ? state_->stats : empty;
}

Status Rebuilder::rebuild(const audio::CorePcmFrame& pcm, audio::ObjectAudioFrame& output) {
    return rebuild_view(pcm.view(), output);
}

Status Rebuilder::rebuild_view(const audio::CorePcmView& pcm, audio::ObjectAudioFrame& output) {
    if (!state_) { return closed(); }
    auto& s = *state_;
    if (!s.failure.ok()) { return s.failure; }
    if (!ready()) {
        return Status::fail(DEKOPHONY_ERR_STATE, "joc", "no complete metadata group is ready");
    }
    if (!pcm.valid() || pcm.layout != s.plan.layout ||
        pcm.pts_samples != s.stats.frames * kSamples) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "joc", "core PCM format or PTS mismatch");
    }

    auto& group = s.groups.front();
    dekophony_frame_params missing{};
    if (!group.params) { dekophony::joc::make_silent_frame_params(&missing); }
    auto& params = group.params ? *group.params : missing;
    if (s.options.lock_initial_phase || !group.params || params.status != DEKOPHONY_FRAME_STATUS_OK) {
        params.dmx_config_idx = s.config;
        params.n_channels = static_cast<std::uint8_t>(dekophony::joc::num_channels_for_config(s.config));
    }
    const auto count = params.n_channels;
    s.lanes.resize(count * kSamples);
    s.lfe.resize(kSamples);
    for (std::size_t n = 0; n < kSamples; ++n) {
        const float* sample = pcm.interleaved.data() + n * s.plan.channels;
        for (unsigned lane = 0; lane < count; ++lane) {
            s.lanes[lane * kSamples + n] = sample[s.plan.lane[lane]];
        }
        s.lfe[n] = s.plan.lfe_channel >= 0 ? sample[s.plan.lfe_channel] : 0.0f;
    }

    std::string error;
    const auto status = dekophony::joc::rebuild_object_frame(s.kernel, params, s.lanes.data(), s.lfe.data(),
                                               count, group.params != nullptr, s.gain,
                                               &output.pcm_planar, &error);
    if (!status.ok()) {
        s.failure = status;
        return status;
    }
    output.pts_samples = pcm.pts_samples;
    output.sample_rate = pcm.sample_rate;
    output.frame_samples = kSamples;
    output.object_count = DEKOPHONY_MAX_OBJECTS;
    output.object_delay_samples = s.options.object_delay_samples;
    output.outer_offset = group.outer_offset;
    output.metadata = std::move(group.scene);
    s.stats.last_object_count = params.n_objects;
    s.stats.last_clipgain = params.clipgain;
    ++s.stats.frames;
    s.groups.pop_front();
    return Status::success();
}

}  // namespace dekophony::rebuild
