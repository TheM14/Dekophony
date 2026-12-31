#include "dekophony/atmos_master_exporter.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <utility>
#include <variant>

#include "adm_writer.h"
#include "damf_writer.h"
#include "foundation/fs_utf8.h"
#include "foundation/metadata_timing.h"
#include "foundation/stages.h"
#include "master_pcm_spool.h"

namespace dekophony::atmos {

std::vector<Status> validation_errors(const Options& options) {
    std::vector<Status> errors;
    if (options.format != Format::AdmBwf && options.format != Format::Damf) {
        errors.push_back(Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "format", "expected ADM BWF or DAMF"));
    } else if (!resolve_bed(options)) {
        const char* message = options.format == Format::Damf
                                  ? "DAMF bed layout must be 0.1, 5.1, 7.1 or 7.1.2"
                                  : "ADM BWF bed layout must be 5.1, 7.1 or 7.1.2";
        errors.push_back(Status::fail(DEKOPHONY_ERR_LAYOUT_UNSUPPORTED, "bed_layout", message));
    }
    if (options.binaural_mode > BinauralMode::Unspecified) {
        errors.push_back(Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "binaural_mode",
                                      "master binaural mode must be off/near/far/mid/unspecified"));
    }
    if (options.trajectory_mode > TrajectoryMode::Dense64) {
        errors.push_back(Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "trajectory_mode",
                                      "trajectory mode must be compact or dense64"));
    } else if (options.format == Format::Damf && options.trajectory_mode == TrajectoryMode::Dense64) {
        errors.push_back(Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "trajectory_mode", "dense64 is only for ADM BWF"));
    }
    if (options.format == Format::Damf && options.adm_trim) {
        errors.push_back(Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, "adm_trim", "programme trim is only for ADM BWF"));
    }
    return errors;
}

struct MasterExporter::State {
    Options options;
    MasterLayout layout;
    std::variant<AdmBwfWriter, DamfWriter> writer;
    MasterPcmSpool pcm_spool;
    std::vector<std::map<std::int64_t, BinauralMode>> commands;

    void collect_modes(const audio::ObjectAudioFrameView& frame) {
        if (!frame.metadata) { return; }
        const auto& scene = *frame.metadata;
        const auto indices = audio::object_indices(scene);
        const auto base = static_cast<std::int64_t>(frame.pts_samples) + frame.outer_offset;
        for (std::size_t i = 0; i < std::min(indices.size(), commands.size()); ++i) {
            const auto& blocks = scene.objects[indices[i]].blocks;
            for (std::size_t b = 0; b < blocks.size(); ++b) {
                const auto mode = blocks[b].render.binaural_mode;
                if (!mode) { continue; }
                const auto coded = base + scene.blocks[b].block_offset_samples;
                const auto sample = timing::binaural_command_sample(coded, frame.object_delay_samples);
                commands[i][sample] = static_cast<BinauralMode>(*mode);
            }
        }
    }

    // Both master formats need one fixed mode per physical object track.
    // Resolve duplicate timestamps and clip to presented PCM before allocating
    // any tracks. Re-entering a mode reuses the same track and trajectory.
    Status plan_tracks(std::int64_t samples) {
        layout.routes.resize(commands.size());
        for (std::uint32_t i = 0; i < commands.size(); ++i) {
            auto& timeline = commands[i];
            if (!timeline.empty() && timeline.begin()->first < samples) { layout.has_object_modes = true; }
            if (timeline.empty() || timeline.begin()->first > 0) { timeline.emplace(0, options.binaural_mode); }
            const auto first = std::prev(timeline.upper_bound(0));
            const auto end = timeline.lower_bound(samples);
            std::array<std::uint32_t, static_cast<unsigned>(BinauralMode::Unspecified) + 1> slots{};
            for (auto it = first; it != end; ++it) { slots[static_cast<unsigned>(it->second)] = 1; }
            for (unsigned m = 0; m < slots.size(); ++m) {
                if (!slots[m]) { continue; }
                slots[m] = static_cast<std::uint32_t>(layout.objects.size());
                layout.objects.push_back({i, static_cast<BinauralMode>(m)});
            }
            auto& routes = layout.routes[i];
            for (auto it = first; it != end; ++it) {
                const auto track = slots[static_cast<unsigned>(it->second)];
                if (routes.empty() || routes.back().track != track) {
                    routes.push_back({std::max<std::int64_t>(0, it->first), track});
                }
            }
        }
        commands.clear();
        if (layout.objects.size() > kMaxObjects || layout.tracks() > kMaxTracks) {
            return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                                "binaural split requires " + std::to_string(layout.objects.size()) +
                                " object tracks (maximum 118 objects, 128 tracks including the bed)");
        }
        return Status::success();
    }
};

MasterExporter::MasterExporter() = default;
MasterExporter::~MasterExporter() = default;

Status MasterExporter::open(const std::string& path, const Options& options) {
    if (state_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "a master is already open");
    }
    if (path.empty() || path.find('\0') != std::string::npos) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "output_path", "invalid master path");
    }
    const auto errors = validation_errors(options);
    if (!errors.empty()) { return errors.front(); }
    const auto& bed = *resolve_bed(options);
    auto next = std::make_unique<State>();
    next->options = options;
    next->layout.bed = bed;
    const bool damf = options.format == Format::Damf;
    if (damf) { next->writer.emplace<DamfWriter>(); }
    const auto output = damf ? damf_manifest_path(path) : path;
    const auto parent = fs_utf8::to_path(output).parent_path();
    std::error_code ec;
    if (!parent.empty()) { std::filesystem::create_directories(parent, ec); }
    if (ec) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput,
                            "cannot create master output directory " + fs_utf8::from_path(parent));
    }
    // Reserve the scratch file before the ADM writer can truncate any existing WAV.
    auto opened = next->pcm_spool.open(output);
    if (!opened.ok()) { return opened; }
    opened = std::visit([&](auto& writer) { return writer.open(output); }, next->writer);
    if (!opened.ok()) { return opened; }
    stats_ = {bed.name, 0, 0, 0};
    state_ = std::move(next);
    return Status::success();
}

Status MasterExporter::write(const audio::ObjectAudioFrame& frame) {
    return write_view(frame.view());
}

Status MasterExporter::write_view(const audio::ObjectAudioFrameView& frame) {
    if (!state_ || frame.pts_samples != stats_.samples) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "master closed or non-contiguous PCM");
    }
    auto& layout = state_->layout;
    if (frame.object_count > kMaxObjects || frame.object_count + layout.bed.count > kMaxTracks) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "Atmos master supports at most 118 objects and 128 tracks including the bed");
    }
    if (stats_.tracks && frame.object_count != state_->commands.size()) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "object count must remain constant within a master");
    }
    // The metadata clock is signed. Leave room for a block offset, delay,
    // ramp and rounding to the next processing boundary.
    constexpr auto limit = std::numeric_limits<std::int64_t>::max() -
                           4LL * std::numeric_limits<std::uint32_t>::max();
    if (frame.pts_samples > static_cast<std::uint64_t>(limit) ||
        frame.outer_offset < -limit || frame.outer_offset > limit - static_cast<std::int64_t>(frame.pts_samples)) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput, "metadata time out of range");
    }
    const auto status = state_->pcm_spool.append(frame, stats_);
    if (status.ok()) {
        // The source count is fixed now. Physical tracks depend on the whole master.
        if (!stats_.tracks) {
            state_->commands.resize(frame.object_count);
            stats_.tracks = layout.bed.count + frame.object_count;
        }
        state_->collect_modes(frame);
        std::visit([&](auto& writer) { writer.submit_metadata(frame); }, state_->writer);
    } else if (status.code() == DEKOPHONY_ERR_OUTPUT_WRITE) {
        abort();
    }
    return status;
}

Status MasterExporter::finalize() {
    if (!state_ || !stats_.samples) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "no open master with audio to finalize");
    }
    auto current = std::move(state_);
    auto completed = stats_;
    const auto plan = current->plan_tracks(static_cast<std::int64_t>(completed.samples));
    if (!plan.ok()) { return plan; }
    completed.tracks = current->layout.tracks();
    const auto status = std::visit([&](auto& writer) {
        return writer.finalize(current->options, current->layout, current->pcm_spool, completed);
    }, current->writer);
    if (status.ok()) { stats_ = std::move(completed); }
    return status;
}

void MasterExporter::abort() { state_.reset(); }

}  // namespace dekophony::atmos
