#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dekophony/object_audio.h"
#include "dekophony/status.h"

namespace dekophony::atmos {

enum class Format { AdmBwf, Damf };
enum class BinauralMode : std::uint32_t { Off = 0, Near = 1, Far = 2, Mid = 3, Unspecified = 4 };
enum class TrajectoryMode : std::uint32_t { Compact, Dense64 };

struct Options {
    Format format = Format::AdmBwf;
    // Omit for 5.1 (ADM BWF) or 0.1 (DAMF). An explicit empty name is invalid.
    std::optional<std::string> bed_layout;
    BinauralMode binaural_mode = BinauralMode::Mid;  // non-LFE bed and initial object default
    TrajectoryMode trajectory_mode = TrajectoryMode::Compact;  // Dense64 is ADM only
    // Optional programme trim known before the first frame, e.g. for a short excerpt.
    // Otherwise ADM uses the first trim in up to 64 leading frames.
    std::optional<audio::ProgramTrim> adm_trim;
};

struct Statistics {
    std::string bed_layout;
    std::uint32_t tracks = 0;      // bed + inputs while writing, final physical count after splitting
    std::uint64_t samples = 0;      // per track
    std::uint64_t transitions = 0;  // finalized object blocks (ADM) or events (DAMF)
    double input_peak = 0;         // running absolute sample peak across LFE and objects
    double attenuation_db = 0;     // positive reduction, finalized only when input_peak > 1
    double output_peak = 0;        // after attenuation, before 24-bit quantization
};

// Empty on success. Each diagnostic names the invalid option in Status::stage().
std::vector<Status> validation_errors(const Options& options);

// UTF-8 paths. Use these helpers to avoid overwriting DAMF sidecars with reports.
inline std::string damf_manifest_path(const std::string& path) {
    return path.ends_with(".atmos") ? path : path + ".atmos";
}
bool is_damf_member(const std::string& manifest, const std::string& path);

// One open master at a time. Feed contiguous 48 kHz frames starting at PTS 0,
// with LFE followed by 0..118 object planes. The first accepted frame fixes the
// object count for this master. The caller retains ownership of each frame.
// write() spools finite float PCM beside the output. finalize() applies one
// gain to the entire master, targeting -0.1 dBFS only if input_peak exceeds 1.
class MasterExporter {
public:
    MasterExporter();
    ~MasterExporter();
    MasterExporter(const MasterExporter&) = delete;
    MasterExporter& operator=(const MasterExporter&) = delete;

    Status open(const std::string& path, const Options& options = {});
    Status write(const audio::ObjectAudioFrame& frame);
    Status write_view(const audio::ObjectAudioFrameView& frame);
    Status finalize();
    void abort();
    const Statistics& stats() const { return stats_; }

private:
    struct State;
    std::unique_ptr<State> state_;
    Statistics stats_;
};

}  // namespace dekophony::atmos
