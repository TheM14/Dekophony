#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace dekophony::cli {

enum class HelpLanguage { Automatic, Chinese, English };

void print_usage(HelpLanguage language = HelpLanguage::Automatic);

inline constexpr double kWavTailSeconds = 2.0;

struct Options {
    std::string input;
    std::string input_format = "auto";
    bool wav = false;
    bool list_input_layouts = false;
    std::string input_layout = "auto";
    std::uint32_t output_rate = 48000;
    std::string output;
    std::string speaker_output;
    std::string binaural_output;
    std::string speaker_layout;
    bool binaural = false;
    bool damf = false;
    std::string bed_layout;
    std::string speaker_format = "float32";
    std::string binaural_format = "float32";
    std::string clip_action = "ask";
    int speaker_metadata_offset = 1473;
    std::string binaural_mode = "mid";
    std::string personalized_headphone;
    bool personalized_headphone_used = false;
    int rosella_filterbank = 1;
    bool rosella_filterbank_set = false;
    double binaural_tail_seconds = 5.0;
    double binaural_tail_threshold = 1.0e-8;
    int binaural_chunk_frames = 64;
    double gain_db = 0.0;
    double duration = 0.0;
    bool duration_set = false;
    int object_delay_samples = 1473;
    std::string trajectory_mode = "compact";
    std::uint64_t audio_track = 0;
    std::uint16_t program = 0;
    std::string audio_language;
    std::string init_segment;
    double eac3_drc_scale = 0.0;
    int eac3_target_level = 0;
    std::string backend = "auto";
    std::string native_library;
    int native_threads = 0;
    bool native_threads_set = false;
    std::string metadata_dir;
    std::string metadata_cache;
    std::string metadata_backend = "auto";
    std::string print_metadata = "none";
    std::string metadata_json;
    bool metadata_only = false;
    bool keep_raw = false;
    bool skip_sha256 = false;
    int progress_every = 1000;
    // File handling and diagnostics.
    std::string bed;
    std::string work_dir;
    std::string report_json;
    bool report_json_set = false;
    bool dry_run = false;
    bool quiet = false;
    std::optional<HelpLanguage> help;
    bool version = false;
};

}  // namespace dekophony::cli
