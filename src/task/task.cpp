#include "task/task.h"
#include "foundation/fs_utf8.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "adm/adm_metadata.h"
#include "adm/adm_tracks.h"
#include "binaural/jochrtf_runtime.h"
#include "eac3_transport/eac3_reader.h"
#include "emdf/emdf_parser.h"
#include "foundation/mini_json.h"
#include "foundation/sha256.h"
#include "hrtf/jochrtf.h"
#include "hrtf/rosella_bank.h"
#include "hrtf/rosella_model.h"
#include "hrtf/rosella_renderer.h"
#include "io/adm_writer.h"
#include "eac3_decoder/file_input.h"
#include "io/wav_writer.h"
#include "joc_bitstream/joc_parser.h"
#include "joc_bitstream/bed_layout_map.h"
#include "joc/rebuilder.h"
#include "oamd/oamd_parser.h"
#include "speaker/speaker_step.h"
#include "telemetry/event_bus.h"

namespace joc::task {

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kReadChunk = 1u << 20;
constexpr double kDefaultTailThreshold = 1.0e-8;

std::string fmt(const char* format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return std::string(buffer);
}

struct Settings {
    std::string input_path;
    std::string output_path;
    std::string layout;
    std::string hrtf_path;
    std::string kernels_path;
    std::string personalized_headphone_path;
    std::uint32_t jochrtf_room = 1;
    std::uint32_t rosella_filterbank = JOC_ROSELLA_FILTERBANK_PUBLIC;
    std::uint32_t operation = JOC_OP_ADM_BWF;
    std::uint32_t output_format = JOC_FORMAT_FLOAT32;
    std::uint32_t adm_binaural_mode = JOC_BINAURAL_MID;
    std::uint32_t trajectory_mode = JOC_TRAJECTORY_COMPACT;
    std::uint32_t object_delay_samples = 1473;
    std::uint32_t speaker_metadata_offset = 1473;
    std::uint32_t binaural_mode = JOC_BINAURAL_MID;
    std::uint32_t progress_interval = 1000;
    std::uint32_t native_threads = 0;
    std::uint32_t flags = 0;
    std::uint32_t clip_action = JOC_CLIP_ASK;
    std::uint32_t print_metadata = 0;
    std::string metadata_json_path;
    bool metadata_only = false;
    double gain_db = 0.0;
    double tail_seconds = 5.0;
    double tail_threshold = kDefaultTailThreshold;
    double drc_scale = 0.0;
    std::int32_t target_level = 0;
    std::uint64_t duration_frames = 0;
    const joc_cancel_token* cancel = nullptr;
};

Settings normalise(const joc_task_config& raw) {
    Settings cfg;
    if (raw.input_path != nullptr) { cfg.input_path = raw.input_path; }
    if (raw.output_path != nullptr) { cfg.output_path = raw.output_path; }
    if (raw.speaker_layout_name != nullptr) { cfg.layout = raw.speaker_layout_name; }
    if (raw.hrtf_path != nullptr) { cfg.hrtf_path = raw.hrtf_path; }
    if (raw.personalized_headphone_path != nullptr) {
        cfg.personalized_headphone_path = raw.personalized_headphone_path;
    }
    cfg.jochrtf_room = raw.jochrtf_room;
    // Kept verbatim so validate() can reject an out-of-range value; 0 is the
    // documented "unset" spelling of the public bank.
    cfg.rosella_filterbank = raw.rosella_filterbank;
    if (raw.kernels_path != nullptr) { cfg.kernels_path = raw.kernels_path; }
    cfg.operation = raw.operation;
    cfg.output_format = raw.output_format;
    cfg.flags = raw.flags;
    cfg.clip_action = raw.clip_action;
    cfg.print_metadata = raw.print_metadata;
    cfg.metadata_only = (raw.flags & JOC_TASK_F_METADATA_ONLY) != 0u;
    if (raw.metadata_json_path != nullptr) { cfg.metadata_json_path = raw.metadata_json_path; }
    cfg.gain_db = raw.gain_db;
    cfg.drc_scale = raw.eac3_drc_scale;
    cfg.target_level = raw.eac3_target_level;
    cfg.duration_frames = raw.duration_frames;
    cfg.cancel = raw.cancel;
    // config still produces the reference behaviour (plan 26.1).
    if (raw.object_delay_samples != 0u) { cfg.object_delay_samples = raw.object_delay_samples; }
    if (raw.speaker_metadata_offset != 0u) {
        cfg.speaker_metadata_offset = raw.speaker_metadata_offset;
    }
    if (raw.progress_interval_frames != 0u) { cfg.progress_interval = raw.progress_interval_frames; }
    if (raw.binaural_tail_seconds > 0.0) { cfg.tail_seconds = raw.binaural_tail_seconds; }
    if (raw.binaural_tail_threshold > 0.0) { cfg.tail_threshold = raw.binaural_tail_threshold; }
    if (raw.native_threads != 0u) { cfg.native_threads = raw.native_threads; }
    if (raw.operation == JOC_OP_BINAURAL) {
        cfg.binaural_mode = raw.binaural_mode != 0u ? raw.binaural_mode : JOC_BINAURAL_MID;
        cfg.adm_binaural_mode = raw.adm_binaural_mode;
    } else {
        cfg.binaural_mode = raw.binaural_mode != 0u ? raw.binaural_mode : JOC_BINAURAL_MID;
        cfg.adm_binaural_mode =
            raw.adm_binaural_mode != 0u ? raw.adm_binaural_mode : JOC_BINAURAL_MID;
    }
    if (raw.trajectory_mode != 0u) { cfg.trajectory_mode = raw.trajectory_mode; }
    return cfg;
}

void add_issue(std::vector<joc_validation_issue>* issues, joc_error code, std::uint32_t severity,
               const char* field, const std::string& message) {
    if (issues == nullptr) {
        return;
    }
    joc_validation_issue issue{};
    issue.code = code;
    issue.severity = severity;
    std::snprintf(issue.field, sizeof(issue.field), "%s", field);
    std::snprintf(issue.message, sizeof(issue.message), "%s", message.c_str());
    issues->push_back(issue);
}

bool cancelled(const Settings& cfg) {
    return cfg.cancel != nullptr && joc_cancel_token_is_requested(cfg.cancel) != 0;
}

// One audio frame is every syncframe up to (and excluding) the first repeated
// (codec, strmtyp, substreamid) combination: a 7-channel program interleaves an
// independent substream with a dependent one, and an AC-3 core may come first.
std::uint64_t count_frames(const std::string& path) {
    std::ifstream input = fs_utf8::open_input(path);
    if (!input) {
        return 0;
    }
    ::joc::eac3::FrameReader reader;
    std::vector<char> chunk(kReadChunk);
    std::uint64_t frames = 0;
    bool done = false;
    std::vector<::joc::eac3::Frame> group;
    while (!done) {
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = input.gcount();
        if (got > 0) {
            reader.push(reinterpret_cast<const std::uint8_t*>(chunk.data()),
                        static_cast<std::size_t>(got));
        } else {
            reader.finish();
            done = true;
        }
        for (;;) {
            ::joc::eac3::Frame frame;
            const ::joc::eac3::FrameReader::Next state = reader.next(&frame);
            if (state == ::joc::eac3::FrameReader::Next::End) {
                break;
            }
            if (state == ::joc::eac3::FrameReader::Next::Fail) {
                return frames + (group.empty() ? 0u : 1u);
            }
            bool repeats = false;
            for (const ::joc::eac3::Frame& prior : group) {
                if (prior.same_stream(frame)) {
                    repeats = true;
                    break;
                }
            }
            if (repeats) {
                ++frames;
                group.clear();
            }
            group.push_back(frame);
        }
    }
    if (!group.empty()) {
        ++frames;
    }
    return frames;
}

bool stdin_is_interactive() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

// Reads the programme trim element from the leading audio frames, without
// rendering them.  The ADM master metadata carries it, and the reference scans
// the first 64 audio frames for it.
Status probe_atmos_trim(const std::string& path, std::uint64_t max_frames,
                        oamd::OamdTrim* trim, bool* present) {
    *present = false;
    std::ifstream input = fs_utf8::open_input(path);
    if (!input) {
        return Status::success();
    }
    ::joc::eac3::FrameReader reader;
    std::vector<char> chunk(1u << 16);
    std::vector<::joc::eac3::Frame> group;
    std::uint64_t frames = 0;
    auto scan_group = [&]() -> bool {
        for (const ::joc::eac3::Frame& frame : group) {
            bool has_joc = false;
            ::joc::emdf::Container container;
            if (!::joc::emdf::find_joc_emdf_optional(
                     frame.data, frame.size, &has_joc, &container,
                     &::joc::joc::score_container_as_joc, nullptr)
                     .ok() ||
                !has_joc) {
                continue;
            }
            const ::joc::emdf::Payload* payload = container.find(::joc::emdf::kIdOamd);
            if (payload == nullptr) {
                continue;
            }
            std::vector<std::uint8_t> bytes;
            if (!::joc::emdf::extract_payload_bytes(frame.data, frame.size, *payload, &bytes)
                     .ok()) {
                continue;
            }
            oamd::OamdUpdate update;
            if (!oamd::parse_id11_state(bytes.data(), bytes.size(), &update).ok() ||
                !update.has_trim) {
                continue;
            }
            *trim = update.trim;
            *present = true;
            return true;
        }
        group.clear();
        return false;
    };
    bool done = false;
    while (!done) {
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = input.gcount();
        if (got > 0) {
            reader.push(reinterpret_cast<const std::uint8_t*>(chunk.data()),
                        static_cast<std::size_t>(got));
        } else {
            reader.finish();
            done = true;
        }
        for (;;) {
            ::joc::eac3::Frame frame;
            const ::joc::eac3::FrameReader::Next state = reader.next(&frame);
            if (state != ::joc::eac3::FrameReader::Next::Ok) {
                break;
            }
            bool repeats = false;
            for (const ::joc::eac3::Frame& prior : group) {
                if (prior.same_stream(frame)) {
                    repeats = true;
                    break;
                }
            }
            if (repeats) {
                ++frames;
                if (scan_group() || frames >= max_frames) {
                    return Status::success();
                }
            }
            group.push_back(frame);
        }
    }
    if (!group.empty()) {
        scan_group();
    }
    return Status::success();
}

// Rendered PCM is spooled to a float32 file so the output format can be decided
// once the peak is known, which is what makes --clip-action possible; the
// reference CLI spools for the same reason.
class PcmSpool {
public:
    ~PcmSpool() { close(); }

    Status open(const std::string& path, std::uint32_t channels, bool trim, double threshold) {
        path_ = path;
        channels_ = channels;
        trim_ = trim;
        threshold_ = threshold;
        // A spool left behind by a killed run would otherwise be appended to by the
        // "wb+" open below; only this exact path is ever removed.
        if (fs_utf8::exists(path)) {
            std::error_code ignored;
            std::filesystem::remove(fs_utf8::to_path(path), ignored);
        }
        file_ = fs_utf8::fopen_spool(path);
        if (file_ == nullptr) {
            return Status::fail(JOC_ERR_OUTPUT_OPEN, stage::kOutput, "cannot open " + path);
        }
        return Status::success();
    }

    // The declared sample budget; write() refuses to grow past it.
    void set_limit(std::uint64_t frames) { limit_frames_ = frames; }

    Status write(const float* interleaved, std::size_t frames) {
        if (frames == 0u || file_ == nullptr) {
            return Status::success();
        }
        // The declared budget is a hard stop: a renderer that overproduces must fail
        // here, not after writing an unbounded spool.
        if (limit_frames_ != 0u && position_ + frames > limit_frames_) {
            return Status::fail(JOC_ERR_RENDER_FAILED, stage::kOutput,
                                "binaural output exceeded its declared budget: " +
                                    std::to_string(position_ + frames) + " > " +
                                    std::to_string(limit_frames_) + " samples");
        }
        for (std::size_t index = 0; index < frames; ++index) {
            double per_sample = 0.0;
            for (std::uint32_t channel = 0; channel < channels_; ++channel) {
                const double value =
                    std::abs(static_cast<double>(interleaved[index * channels_ + channel]));
                per_sample = std::max(per_sample, value);
            }
            peak_ = std::max(peak_, per_sample);
            if (per_sample > 1.0) {
                ++clipped_;
            }
            if (trim_ && per_sample > threshold_) {
                last_above_ = position_ + index;
                any_above_ = true;
            }
        }
        const std::size_t count = frames * channels_;
        if (std::fwrite(interleaved, sizeof(float), count, file_) != count) {
            return Status::fail(JOC_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write the PCM spool");
        }
        position_ += frames;
        return Status::success();
    }

    // Trailing near-silence is dropped, but never below `minimum` frames.
    std::uint64_t kept(std::uint64_t minimum) const {
        if (!trim_) {
            return position_;
        }
        const std::uint64_t last = any_above_ ? last_above_ + 1u : 0u;
        return std::min(position_, std::max(minimum, last));
    }

    // `report` is called with (frames written so far, total) so a long finalize is
    // visibly alive instead of looking hung.
    Status copy_to(io::WavWriter* writer, std::uint64_t keep,
                   const std::function<void(std::uint64_t, std::uint64_t)>& report = {}) {
        if (file_ == nullptr) {
            return Status::fail(JOC_ERR_STATE, stage::kOutput, "the PCM spool is closed");
        }
        std::fflush(file_);
        if (std::fseek(file_, 0, SEEK_SET) != 0) {
            return Status::fail(JOC_ERR_IO, stage::kOutput, "cannot rewind the PCM spool");
        }
        constexpr std::size_t kBlockFrames = 4096;
        std::vector<float> block(kBlockFrames * channels_);
        std::vector<double> converted(kBlockFrames * channels_);
        std::uint64_t remaining = keep;
        while (remaining > 0u) {
            const std::size_t frames =
                static_cast<std::size_t>(std::min<std::uint64_t>(remaining, kBlockFrames));
            const std::size_t count = frames * channels_;
            if (std::fread(block.data(), sizeof(float), count, file_) != count) {
                return Status::fail(JOC_ERR_IO, stage::kOutput, "cannot read the PCM spool");
            }
            for (std::size_t index = 0; index < count; ++index) {
                converted[index] = static_cast<double>(block[index]);
            }
            const Status written = writer->write(converted.data(), frames);
            if (!written.ok()) {
                return written;
            }
            remaining -= frames;
            if (report) {
                report(keep - remaining, keep);
            }
        }
        return Status::success();
    }

    double peak() const { return peak_; }
    std::uint64_t clipped() const { return clipped_; }
    std::uint64_t position() const { return position_; }

    void close() {
        if (file_ != nullptr) {
            std::fclose(file_);
            file_ = nullptr;
            fs_utf8::remove(path_);
        }
    }

private:
    std::FILE* file_ = nullptr;
    std::string path_;
    std::uint32_t channels_ = 0;
    bool trim_ = false;
    double threshold_ = kDefaultTailThreshold;
    double peak_ = 0.0;
    std::uint64_t clipped_ = 0;
    std::uint64_t position_ = 0;
    std::uint64_t last_above_ = 0;
    std::uint64_t limit_frames_ = 0;
    bool any_above_ = false;
};

// Mirrors the reference CLI's choose_pcm_output_format.
Status decide_output_format(const Settings& cfg, telemetry::EventBus* bus, double peak,
                            std::uint64_t clipped, std::uint32_t* actual) {
    *actual = cfg.output_format;
    if (cfg.output_format != JOC_FORMAT_PCM24 || clipped == 0u) {
        return Status::success();
    }
    const std::string notice =
        fmt("[clip] int24 将发生削波：peak=%.9g，超出 [-1,1] 的样本值=%llu", peak,
            static_cast<unsigned long long>(clipped));
    std::fprintf(stderr, "%s\n", notice.c_str());
    bus->warning(notice);
    std::uint32_t action = cfg.clip_action;
    if (action == JOC_CLIP_ASK) {
        if (!stdin_is_interactive()) {
            return Status::fail(JOC_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                                "检测到 int24 削波，但当前不是交互终端；请使用 "
                                "--clip-action continue、--clip-action float32 或 "
                                "--clip-action abort");
        }
        for (;;) {
            std::fputs("继续写 int24 并截断 [i] / 改为 float32 [f，默认] / 取消 [a]：", stderr);
            std::fflush(stderr);
            char line[64] = {0};
            if (std::fgets(line, sizeof(line), stdin) == nullptr) {
                return Status::fail(JOC_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                                    "用户因 int24 削波取消输出");
            }
            std::string answer(line);
            while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r' ||
                                       answer.back() == ' ')) {
                answer.pop_back();
            }
            for (char& character : answer) {
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            }
            if (answer.empty() || answer == "f" || answer == "float" || answer == "float32") {
                action = JOC_CLIP_FLOAT32;
                break;
            }
            if (answer == "i" || answer == "int" || answer == "int24" || answer == "c" ||
                answer == "continue") {
                action = JOC_CLIP_CONTINUE;
                break;
            }
            if (answer == "a" || answer == "abort" || answer == "q" || answer == "quit" ||
                answer == "n" || answer == "no") {
                action = JOC_CLIP_ABORT;
                break;
            }
            std::fputs("请输入 i、f 或 a。\n", stderr);
        }
    }
    if (action == JOC_CLIP_CONTINUE) {
        std::fputs("[clip] 将继续写 int24，超范围值会截断到 [-1,1]。\n", stdout);
        *actual = JOC_FORMAT_PCM24;
        return Status::success();
    }
    if (action == JOC_CLIP_FLOAT32) {
        std::fputs("[clip] 已切换为 float32 WAV，不执行截断。\n", stdout);
        *actual = JOC_FORMAT_FLOAT32;
        return Status::success();
    }
    if (action == JOC_CLIP_ABORT) {
        return Status::fail(JOC_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                            "用户因 int24 削波取消输出");
    }
    return Status::fail(JOC_ERR_INVALID_CONFIG, stage::kOutput, "unknown clip action");
}

// Parses the bitstream without decoding or rendering: --metadata-only and the
// diagnostic metadata reports.
Status report_metadata(const Settings& cfg, telemetry::EventBus* bus, const std::string& eac3_path,
                       std::uint64_t total_frames) {
    std::ifstream input = fs_utf8::open_input(eac3_path);
    if (!input) {
        return Status::fail(JOC_ERR_INPUT_NOT_FOUND, stage::kEac3,
                            "cannot open the E-AC-3 stream: " + eac3_path);
    }
    ::joc::eac3::FrameReader reader;
    std::vector<char> chunk(kReadChunk);
    std::vector<std::string> rows;
    std::uint64_t frames = 0;
    std::uint64_t oamd_payloads = 0;
    std::uint64_t objects_total = 0;
    std::uint32_t objects_min = 0xFFFFFFFFu;
    std::uint32_t objects_max = 0u;
    double clipgain_min = 0.0;
    double clipgain_max = 0.0;
    bool stream_done = false;
    Status failure = Status::success();
    std::vector<::joc::eac3::Frame> group;
    while (!stream_done && frames < total_frames) {
        input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = input.gcount();
        if (got > 0) {
            reader.push(reinterpret_cast<const std::uint8_t*>(chunk.data()),
                        static_cast<std::size_t>(got));
        } else {
            reader.finish();
            stream_done = true;
        }
        for (;;) {
            ::joc::eac3::Frame frame;
            const ::joc::eac3::FrameReader::Next state = reader.next(&frame);
            if (state == ::joc::eac3::FrameReader::Next::End) {
                break;
            }
            if (state == ::joc::eac3::FrameReader::Next::Fail) {
                return Status::fail(reader.error(), stage::kEac3, reader.error_message());
            }
            if (frames >= total_frames) {
                stream_done = true;
                break;
            }
            // Count audio frames, not syncframes: a 7-channel program interleaves
            // two substreams and one bed frame covers both.
            bool repeats = false;
            for (const ::joc::eac3::Frame& prior : group) {
                if (prior.same_stream(frame)) {
                    repeats = true;
                    break;
                }
            }
            if (repeats) {
                ++frames;
                group.clear();
                if (frames >= total_frames) {
                    stream_done = true;
                    break;
                }
            }
            group.push_back(frame);
            bool present = false;
            ::joc::emdf::Container container;
            const Status found = ::joc::emdf::find_joc_emdf_optional(
                frame.data, frame.size, &present, &container,
                &::joc::joc::score_container_as_joc, nullptr);
            if (!found.ok()) {
                return Status::fail(found.code(), found.stage(), found.message());
            }
            if (!present || container.find(::joc::emdf::kIdJoc) == nullptr) {
                continue;
            }
            joc_frame_params params{};
            const Status parsed = ::joc::joc::parse_eac3_frame(frame.data, frame.size, &params,
                                                              &container, nullptr);
            if (!parsed.ok()) {
                return Status::fail(parsed.code(), parsed.stage(),
                                    "frame " + std::to_string(frames) + ": " + parsed.message());
            }
            std::uint32_t oamd_objects = 0;
            std::uint32_t oamd_updates = 0;
            if (const ::joc::emdf::Payload* payload = container.find(::joc::emdf::kIdOamd)) {
                std::vector<std::uint8_t> bytes;
                const Status extracted =
                    ::joc::emdf::extract_payload_bytes(frame.data, frame.size, *payload, &bytes);
                if (!extracted.ok()) {
                    return Status::fail(extracted.code(), extracted.stage(), extracted.message());
                }
                ::joc::oamd::OamdUpdate update;
                const Status oamd = ::joc::oamd::parse_id11(bytes.data(), bytes.size(), &update);
                if (!oamd.ok()) {
                    return Status::fail(oamd.code(), oamd.stage(),
                                        "frame " + std::to_string(frames) + ": " + oamd.message());
                }
                ++oamd_payloads;
                oamd_updates = update.object_count;
                oamd_objects = update.object_count;
            }
            objects_total += params.n_objects;
            objects_min = std::min(objects_min, static_cast<std::uint32_t>(params.n_objects));
            objects_max = std::max(objects_max, static_cast<std::uint32_t>(params.n_objects));
            if (frames == 0u) {
                clipgain_min = params.clipgain;
                clipgain_max = params.clipgain;
            } else {
                clipgain_min = std::min(clipgain_min, params.clipgain);
                clipgain_max = std::max(clipgain_max, params.clipgain);
            }
            if (cfg.print_metadata >= 2u) {
                rows.push_back(fmt("frame %6llu: bytes=%5u containers=%u objects=%u clipgain=%.9g "
                                   "oamd=%s(%u updates)",
                                   static_cast<unsigned long long>(frames), frame.size,
                                   static_cast<unsigned>(container.payload_count),
                                   static_cast<unsigned>(params.n_objects), params.clipgain,
                                   oamd_objects != 0u ? "yes" : "no", oamd_updates));
            }
            ++frames;
        }
    }
    if (cfg.print_metadata >= 2u) {
        for (const std::string& row : rows) {
            std::printf("%s\n", row.c_str());
        }
    }
    const double mean_objects = frames != 0u
                                    ? static_cast<double>(objects_total) / static_cast<double>(frames)
                                    : 0.0;
    if (cfg.print_metadata >= 1u) {
        std::printf("metadata summary: frames=%llu objects(min/mean/max)=%u/%.3f/%u "
                    "clipgain=%.9g..%.9g oamd_payloads=%llu\n",
                    static_cast<unsigned long long>(frames),
                    objects_min == 0xFFFFFFFFu ? 0u : objects_min, mean_objects, objects_max,
                    clipgain_min, clipgain_max,
                    static_cast<unsigned long long>(oamd_payloads));
    }
    if (!cfg.metadata_json_path.empty()) {
        const std::string document = json::pretty_object({
            {"input", json::quote(cfg.input_path)},
            {"frames", std::to_string(frames)},
            {"objects_min", std::to_string(objects_min == 0xFFFFFFFFu ? 0u : objects_min)},
            {"objects_mean", fmt("%.6f", mean_objects)},
            {"objects_max", std::to_string(objects_max)},
            {"clipgain_min", fmt("%.9g", clipgain_min)},
            {"clipgain_max", fmt("%.9g", clipgain_max)},
            {"oamd_payloads", std::to_string(oamd_payloads)},
        });
        std::ofstream output = fs_utf8::open_output(cfg.metadata_json_path);
        if (!output) {
            return Status::fail(JOC_ERR_OUTPUT_OPEN, stage::kOutput,
                                "cannot write " + cfg.metadata_json_path);
        }
        output << document << "\n";
    }
    bus->emit(JOC_EV_METADATA_INDEXED, JOC_STAGE_METADATA, JOC_LOG_INFO,
              fmt("metadata: %llu frames, oamd payloads %llu",
                  static_cast<unsigned long long>(frames),
                  static_cast<unsigned long long>(oamd_payloads)));
    std::fflush(stdout);
    return failure;
}

// Feed only a bounded byte chunk at a time. The same Rebuilder groups
// independent and dependent substreams for file tasks and streaming clients.
Status read_metadata(std::ifstream& input, rebuild::Rebuilder& rebuilder) {
    std::uint8_t chunk[16384];
    while (!rebuilder.ready()) {
        input.read(reinterpret_cast<char*>(chunk), sizeof(chunk));
        if (input.bad()) {
            return Status::fail(JOC_ERR_INPUT_FORMAT, "input", "cannot read metadata stream");
        }
        if (!input.gcount()) {
            const auto status = rebuilder.finish_metadata();
            if (!status.ok() || rebuilder.ready()) { return status; }
            return Status::fail(JOC_ERR_INPUT_FORMAT, "input", "metadata ended before core PCM");
        }
        const auto status = rebuilder.push_metadata({chunk, static_cast<std::size_t>(input.gcount())});
        if (!status.ok()) { return status; }
    }
    return Status::success();
}

// ---------------------------------------------------------------------------
// Overlapped frame pipeline
//
// The frame loop used to run its three stages back to back on the calling
// thread: read + decode + JOC rebuild, then the DSP, then the write.  Only the
// DSP is long, so the other two were pure waiting time on the critical path.
// The same three stages now run on three threads and hand frames over through
// two small bounded rings:
//
//   producer thread : E-AC-3 read -> core PCM read -> JOC rebuild   (t_render)
//   calling thread  : speaker / binaural DSP, events, progress      (t_render_dsp)
//   writer thread   : spool / ADM BWF / objects16 intermediate      (t_write)
//
// No stage work changed.  The DSP still consumes frames in strictly increasing
// order on one thread, the writer still writes them in that order, and every
// stage sees the same input it saw before, so the produced bytes are the bytes
// the serial loop produced.  What did change is the order of the stages in time
// -- and therefore the error handling, which now has to arbitrate between
// stages that fail at different moments.  The rule is the serial loop's rule:
// the failure of the lowest frame index wins, ties broken by stage order.
// ---------------------------------------------------------------------------

// Frames in flight in the bitstream ring.  The DSP does not consume at a
// constant rate: the Rosella runtime renders in 64-frame chunks, so one frame in
// 64 costs ~115 ms while the other 63 are nearly free.  A ring smaller than a
// chunk starves the DSP during the cheap frames -- measured: with 3 slots the
// overlap collapsed to zero (the producer had to rebuild every frame on demand
// at 0.41 ms against a DSP that wanted them at 0.04 ms).  One chunk of slack
// lets the bitstream stage do its work inside the render burst instead.  This is
// the only unbounded-looking number here: 64 x 98 KB ~ 6.3 MB, independent of
// the length of the file.
constexpr std::size_t kBitstreamRingDepth = 64;

// The output stage is neither bursty nor slow (it is a buffered write per
// frame), so its ring only has to cover the writer's scheduling latency.
constexpr std::size_t kOutputRingDepth = 4;

// One frame on its way from the bitstream stage to the DSP.
struct JocJob {
    std::uint64_t index = 0;
    audio::ObjectAudioFrame audio;
    unsigned objects = 0;  // for the per-frame trace event
    double clipgain = 0.0;
};

// One rendered frame on its way to disk.  It owns everything the writer needs,
// so the DSP thread can move on while the writer is still on this frame.
struct OutputJob {
    std::uint64_t index = 0;
    std::vector<double> dsp;  // interleaved render, the spool payload
    std::size_t dsp_frames = 0;
    std::vector<float> objects16;  // only when the ADM writer or --keep-raw needs it
    std::vector<audio::BedChannel> fixed_bed;
    oamd::OamdUpdate update;
    bool has_update = false;
    std::int64_t outer_offset = 0;
};

// One producer, one consumer, fixed capacity.  Payloads are handed over by
// swapping, so both sides keep a buffer and the steady state allocates nothing.
// The producer blocks while the ring is full, which is what makes the buffering
// bounded; the consumer blocks while it is empty.
template <typename Payload>
class FrameRing {
public:
    explicit FrameRing(std::size_t capacity) : slots_(capacity == 0u ? 1u : capacity) {}

    FrameRing(const FrameRing&) = delete;
    FrameRing& operator=(const FrameRing&) = delete;

    // Producer side.  False once the peer stopped (failure, cancellation or the
    // normal end), in which case the payload is left untouched.
    bool push(Payload* payload) {
        std::unique_lock<std::mutex> lock(mutex_);
        has_space_.wait(lock, [this] { return count_ < slots_.size() || closed_; });
        if (closed_) {
            return false;
        }
        std::swap(slots_[(head_ + count_) % slots_.size()], *payload);
        ++count_;
        has_item_.notify_one();
        return true;
    }

    // Consumer side.  False once the producer closed the ring and it drained,
    // or once the ring was aborted.
    bool pop(Payload* payload) {
        std::unique_lock<std::mutex> lock(mutex_);
        has_item_.wait(lock, [this] { return count_ != 0u || closed_; });
        if (count_ == 0u || aborted_) {
            return false;
        }
        std::swap(slots_[head_], *payload);
        head_ = (head_ + 1u) % slots_.size();
        --count_;
        has_space_.notify_one();
        return true;
    }

    // Normal end: drain what is queued, then stop.
    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        has_item_.notify_all();
        has_space_.notify_all();
    }

    // Failure or cancellation: stop now and drop what is queued, so a peer
    // blocked in push() or pop() is released immediately.
    void abort() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        aborted_ = true;
        has_item_.notify_all();
        has_space_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable has_item_;
    std::condition_variable has_space_;
    std::vector<Payload> slots_;
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    bool closed_ = false;
    bool aborted_ = false;
};

// The order the serial loop would have met two failures at the same frame.
enum class StageRank : int { kJoc = 0, kDsp = 1, kWrite = 2 };

struct StageFailure {
    bool valid = false;
    std::uint64_t frame = 0;
    int rank = 0;
    joc_error code = JOC_OK;
    std::string stage_text;
    std::string message;
};

// Where each stage leaves the failure that stopped it.  The serial loop always
// reported the failure of the lowest frame index, so that is the one recorded
// and the one every thread reports, whichever stage happens to notice first.
class FailureBoard {
public:
    void record(std::uint64_t frame, StageRank rank, joc_error code,
                const std::string& stage_text, const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failure_.valid &&
            (failure_.frame < frame ||
             (failure_.frame == frame && failure_.rank <= static_cast<int>(rank)))) {
            return;
        }
        failure_.valid = true;
        failure_.frame = frame;
        failure_.rank = static_cast<int>(rank);
        failure_.code = code;
        failure_.stage_text = stage_text;
        failure_.message = message;
    }

    // The earliest failure recorded so far, if there is one.
    bool earliest(StageFailure* out) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!failure_.valid) {
            return false;
        }
        *out = failure_;
        return true;
    }

    // True when a stage already failed on a frame the caller has not reached.
    // The serial loop would have stopped there, so the caller stops too.
    bool before(std::uint64_t frame, StageFailure* out) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!failure_.valid || failure_.frame >= frame) {
            return false;
        }
        *out = failure_;
        return true;
    }

private:
    mutable std::mutex mutex_;
    StageFailure failure_;
};

// The stop flag every stage polls between frames.  A plain bool behind a mutex
// rather than an atomic: the stages touch it once per frame, so the lock costs
// nothing next to a frame of DSP.
class StopFlag {
public:
    void request() {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }

    bool requested() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stop_;
    }

private:
    mutable std::mutex mutex_;
    bool stop_ = false;
};

// The serial loop emitted its progress line after that frame's write, so a
// progress boundary waits for the writer to reach the frame first: the line --
// and any write failure hiding behind it -- is then exactly the serial one.
// The wait costs one handoff every `progress_interval` frames.
class WriteProgress {
public:
    void complete(std::uint64_t frame) {
        std::lock_guard<std::mutex> lock(mutex_);
        completed_ = std::max(completed_, frame + 1u);
        cv_.notify_all();
    }

    // The writer is done: nobody will complete another frame.
    void finish() {
        std::lock_guard<std::mutex> lock(mutex_);
        finished_ = true;
        cv_.notify_all();
    }

    void wait_for(std::uint64_t frame) {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this, frame] { return finished_ || completed_ > frame; });
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::uint64_t completed_ = 0;  // frames written so far
    bool finished_ = false;
};

// Wakes and joins both stage threads.  It is declared after every resource the
// threads touch, so on every exit path -- normal end, early return, failure,
// cancellation or an exception out of the frame loop -- the threads are joined
// before those resources are destroyed.  Without it, a throwing exit would
// destroy a joinable std::thread and terminate.
class StageJoiner {
public:
    StageJoiner(FrameRing<JocJob>* joc_ring, FrameRing<OutputJob>* output_ring, StopFlag* stop,
                std::thread* producer, std::thread* writer)
        : joc_ring_(joc_ring), output_ring_(output_ring), stop_(stop), producer_(producer),
          writer_(writer) {}

    ~StageJoiner() { shutdown(true); }

    StageJoiner(const StageJoiner&) = delete;
    StageJoiner& operator=(const StageJoiner&) = delete;

    // `discard` drops whatever is still queued (failure, cancellation); without
    // it the writer drains the ring first, which is what the normal end wants.
    void shutdown(bool discard) {
        stop_->request();
        if (discard) {
            joc_ring_->abort();
            output_ring_->abort();
        } else {
            joc_ring_->close();
            output_ring_->close();
        }
        if (producer_->joinable()) {
            producer_->join();
        }
        if (writer_->joinable()) {
            writer_->join();
        }
    }

private:
    FrameRing<JocJob>* joc_ring_;
    FrameRing<OutputJob>* output_ring_;
    StopFlag* stop_;
    std::thread* producer_;
    std::thread* writer_;
};

}  // namespace

Status validate(const joc_task_config& raw, std::vector<joc_validation_issue>* issues,
                std::uint32_t* error_count, const decoder::Decoder& backend) {
    const Settings cfg = normalise(raw);
    std::uint32_t errors = 0;
    auto fail = [&](joc_error code, const char* field, const std::string& message) {
        add_issue(issues, code, 2u, field, message);
        ++errors;
    };
    auto warn = [&](joc_error code, const char* field, const std::string& message) {
        add_issue(issues, code, 1u, field, message);
    };

    if (cfg.input_path.empty()) {
        fail(JOC_ERR_INVALID_CONFIG, "input_path", "an input path is required");
    } else if (!fs_utf8::exists(cfg.input_path)) {
        fail(JOC_ERR_INPUT_NOT_FOUND, "input_path", "input not found: " + cfg.input_path);
    }
    if (cfg.output_path.empty()) {
        fail(JOC_ERR_INVALID_CONFIG, "output_path", "an output path is required");
    }
    if (cfg.operation > JOC_OP_BINAURAL) {
        fail(JOC_ERR_INVALID_CONFIG, "operation", "operation must be ADM_BWF, SPEAKER or BINAURAL");
    }
    if (cfg.output_format > JOC_FORMAT_PCM24) {
        fail(JOC_ERR_INVALID_CONFIG, "output_format", "output_format must be FLOAT32 or PCM24");
    }
    if (cfg.clip_action > JOC_CLIP_ABORT) {
        fail(JOC_ERR_INVALID_CONFIG, "clip_action", "clip_action must be ask/continue/float32/abort");
    }
    if (!std::isfinite(cfg.tail_threshold) || cfg.tail_threshold < 0.0) {
        fail(JOC_ERR_INVALID_CONFIG, "binaural_tail_threshold",
             "binaural_tail_threshold must be a finite non-negative value");
    }
    if (cfg.operation == JOC_OP_ADM_BWF) {
        // ADM BWF is inherently 24-bit and this mode has no format option, so a
        // float32 request is simply unused: not a warning, just the mode's nature.
        if (cfg.output_format > JOC_FORMAT_PCM24) {
            fail(JOC_ERR_INVALID_CONFIG, "output_format",
                 "output_format must be FLOAT32 or PCM24");
        }
    }
    if (cfg.operation == JOC_OP_SPEAKER) {
        ::joc::speaker::LayoutInfo layout;
        if (cfg.layout.empty()) {
            fail(JOC_ERR_INVALID_CONFIG, "speaker_layout_name",
                 "a speaker layout is required for the speaker operation");
        } else if (!::joc::speaker::layout_by_name(cfg.layout.c_str(), &layout)) {
            fail(JOC_ERR_LAYOUT_UNSUPPORTED, "speaker_layout_name",
                 "unknown speaker layout: " + cfg.layout);
        }
    }
    if (cfg.operation == JOC_OP_BINAURAL) {
        if (cfg.hrtf_path.empty() && cfg.personalized_headphone_path.empty()) {
            fail(JOC_ERR_INVALID_CONFIG, "hrtf_path",
                 "a Rosella model or a compiled HRTF (.jochrtf) is required for the "
                 "binaural operation");
        } else if (!cfg.personalized_headphone_path.empty() &&
                   !fs_utf8::exists(cfg.personalized_headphone_path)) {
            fail(JOC_ERR_HRTF_NOT_FOUND, "personalized_headphone_path",
                 "personalized headphone model not found: " + cfg.personalized_headphone_path);
        } else if (cfg.personalized_headphone_path.empty() && !fs_utf8::exists(cfg.hrtf_path)) {
            fail(JOC_ERR_HRTF_NOT_FOUND, "hrtf_path", "HRTF cache not found: " + cfg.hrtf_path);
        }
        // The filterbank tables are compiled in; a path is only a verification override.
        if (!cfg.kernels_path.empty() && !fs_utf8::exists(cfg.kernels_path)) {
            fail(JOC_ERR_HRTF_NOT_FOUND, "kernels_path",
                 "kernel tables not found: " + cfg.kernels_path);
        }
        if (cfg.binaural_mode == JOC_BINAURAL_OFF) {
            fail(JOC_ERR_INVALID_CONFIG, "binaural_mode",
                 "binaural_mode off is only meaningful for ADM output");
        }
        if (cfg.rosella_filterbank > JOC_ROSELLA_FILTERBANK_CAPTURED) {
            fail(JOC_ERR_INVALID_CONFIG, "rosella_filterbank",
                 "rosella_filterbank must be 1 (public) or 2 (captured)");
        } else if (cfg.rosella_filterbank == JOC_ROSELLA_FILTERBANK_CAPTURED &&
                   cfg.personalized_headphone_path.empty()) {
            fail(JOC_ERR_INVALID_CONFIG, "rosella_filterbank",
                 "rosella_filterbank 2 only applies to a Rosella .personalized_headphone input");
        }
    }
    if (cfg.operation == JOC_OP_ADM_BWF) {
        if (cfg.adm_binaural_mode > 4u) {
            fail(JOC_ERR_INVALID_CONFIG, "adm_binaural_mode",
                 "adm binaural mode must be off/near/far/mid/unspecified");
        }
        if (cfg.trajectory_mode > JOC_TRAJECTORY_DENSE64) {
            fail(JOC_ERR_INVALID_CONFIG, "trajectory_mode",
                 "trajectory mode must be compact or dense64");
        }
    }
    if (!std::isfinite(cfg.gain_db) || cfg.gain_db < -200.0 || cfg.gain_db > 200.0) {
        fail(JOC_ERR_INVALID_CONFIG, "gain_db", "gain_db must be a finite value in [-200, 200]");
    }
    if (cfg.native_threads > 15u) {
        warn(JOC_ERR_INVALID_CONFIG, "native_threads",
             "native_threads is clamped to the 15 JOC objects");
    }
    const decoder::ElementaryFile input(raw.input_path, raw.ffmpeg_path, raw.work_dir);
    auto available = input.check();
    if (available.ok() && !cfg.metadata_only) {
        available = backend.check();
    }
    if (!available.ok()) {
        fail(available.code(), available.stage().c_str(), available.message());
    } else if (!input.needs_demux() && raw.ffmpeg_path && *raw.ffmpeg_path &&
               (cfg.metadata_only || (raw.bed_path && *raw.bed_path)) &&
               fs_utf8::find_executable(raw.ffmpeg_path).empty()) {
        warn(JOC_ERR_LIBRARY_MISSING, "ffmpeg_path",
             "ffmpeg not found; this task does not need ffmpeg, so the option is unused");
    }
    if (error_count != nullptr) {
        *error_count = errors;
    }
    return errors == 0 ? Status::success()
                       : Status::fail(JOC_ERR_INVALID_CONFIG, stage::kOutput,
                                      std::to_string(errors) + " configuration error(s)");
}

Status run(const joc_task_config& raw, const joc_event_sink* sink, joc_task_result* out,
           decoder::Decoder& backend) {
    const Settings cfg = normalise(raw);
    const auto started = Clock::now();
    telemetry::EventBus bus(sink);
    bus.emit(JOC_EV_TASK_STARTED, JOC_STAGE_INPUT, JOC_LOG_INFO, "task started");

    if (out != nullptr) {
        std::memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(joc_task_result);
        out->struct_version = JOC_TASK_RESULT_VERSION;
    }

    std::vector<joc_validation_issue> issues;
    std::uint32_t error_count = 0;
    const Status validated = validate(raw, &issues, &error_count, backend);
    for (const joc_validation_issue& issue : issues) {
        if (issue.severity >= 2u) {
            bus.error(issue.code, issue.field, issue.message);
        } else {
            bus.warning(std::string(issue.field) + ": " + issue.message);
        }
    }
    auto finalize_with_error = [&](joc_error code, const std::string& stage_text,
                                   const std::string& message) -> Status {
        bus.error(code, stage_text, message);
        if (out != nullptr) {
            out->status = JOC_TASK_FAILED;
            out->error_code = static_cast<std::uint32_t>(code);
            std::snprintf(out->error_stage, sizeof(out->error_stage), "%s", stage_text.c_str());
            std::snprintf(out->error_message, sizeof(out->error_message), "%s", message.c_str());
            out->t_total = std::chrono::duration<double>(Clock::now() - started).count();
        }
        bus.emit(JOC_EV_TASK_FAILED, JOC_STAGE_DONE, JOC_LOG_ERROR, message, code);
        return Status::fail(code, stage_text, message);
    };
    if (!validated.ok()) {
        return finalize_with_error(JOC_ERR_INVALID_CONFIG, "config",
                                   issues.empty() ? validated.message() : issues.front().message);
    }

    const auto decode_started = Clock::now();
    decoder::ElementaryFile source(raw.input_path, raw.ffmpeg_path, raw.work_dir);
    if (source.needs_demux()) {
        bus.stage(JOC_STAGE_INPUT, "extracting the E-AC-3 elementary stream");
    }
    const auto prepared = source.prepare();
    if (!prepared.ok()) {
        return finalize_with_error(prepared.code(), prepared.stage(), prepared.message());
    }
    const auto& eac3_path = source.path();
    const auto input_frames = count_frames(eac3_path);
    std::uint64_t total_frames = input_frames;
    if (total_frames == 0u) {
        return finalize_with_error(JOC_ERR_INPUT_FORMAT, "input", "no E-AC-3 frames found");
    }
    if (cfg.duration_frames != 0u && cfg.duration_frames < total_frames) {
        total_frames = cfg.duration_frames;
    }
    bus.set_totals(total_frames, total_frames * static_cast<std::uint64_t>(JOC_FRAME_SAMPLES));
    bus.emit(JOC_EV_INPUT_OPENED, JOC_STAGE_INPUT, JOC_LOG_INFO, "input: " + cfg.input_path);
    bus.emit(JOC_EV_METADATA_INDEXED, JOC_STAGE_METADATA, JOC_LOG_INFO,
             fmt("%llu frames, %.2f s", static_cast<unsigned long long>(total_frames),
                 static_cast<double>(total_frames) *
                     static_cast<double>(JOC_FRAME_SAMPLES) / 48000.0));

    if (cfg.metadata_only || cfg.print_metadata != 0u || !cfg.metadata_json_path.empty()) {
        const Status reported = report_metadata(cfg, &bus, eac3_path, total_frames);
        if (!reported.ok()) {
            return finalize_with_error(reported.code(), reported.stage(), reported.message());
        }
    }
    if (cfg.metadata_only) {
        if (out != nullptr) {
            out->status = JOC_TASK_OK;
            out->input_frames = total_frames;
            out->duration_sec = static_cast<double>(total_frames) *
                                static_cast<double>(JOC_FRAME_SAMPLES) / 48000.0;
            out->t_decode_bed = std::chrono::duration<double>(Clock::now() - decode_started).count();
            out->t_total = std::chrono::duration<double>(Clock::now() - started).count();
        }
        bus.emit(JOC_EV_TASK_COMPLETED, JOC_STAGE_DONE, JOC_LOG_INFO,
                 fmt("metadata only: %llu frames",
                     static_cast<unsigned long long>(total_frames)));
        return Status::success();
    }

    rebuild::Rebuilder rebuilder;
    auto setup = rebuilder.open({cfg.gain_db, cfg.native_threads, cfg.object_delay_samples,
                                 cfg.duration_frames, /*lock_initial_phase=*/true});
    std::ifstream input = fs_utf8::open_input(eac3_path);
    if (!input) {
        return finalize_with_error(JOC_ERR_INPUT_NOT_FOUND, "input",
                                   "cannot open the E-AC-3 stream: " + eac3_path);
    }
    if (setup.ok()) { setup = read_metadata(input, rebuilder); }
    if (!setup.ok()) {
        return finalize_with_error(setup.code(), setup.stage(), setup.message());
    }

    bus.stage(JOC_STAGE_DECODE, "opening the aligned core PCM stream");
    struct DecoderGuard {
        decoder::Decoder& backend;
        ~DecoderGuard() { backend.close(); }
    } guard{backend};
    const auto opened = backend.open({eac3_path, rebuilder.layout(), input_frames,
                                      cfg.drc_scale, cfg.target_level, cfg.duration_frames});
    if (!opened.ok()) {
        return finalize_with_error(opened.code(), opened.stage(), opened.message());
    }
    const double t_decode = std::chrono::duration<double>(Clock::now() - decode_started).count();

    ::joc::speaker::SpeakerStep speaker;
    bool bed_positions_ready = false;
    // The ADM master metadata carries the programme's trim element, scanned
    // from the leading frames before rendering starts.
    ::joc::oamd::OamdTrim adm_trim;
    bool adm_trim_present = false;
    if (cfg.operation == JOC_OP_ADM_BWF) {
        probe_atmos_trim(eac3_path, 64, &adm_trim, &adm_trim_present);
    }
    const bool speaker_enabled = cfg.operation == JOC_OP_SPEAKER;
    if (speaker_enabled) {
        if (!::joc::speaker::layout_by_name(cfg.layout.c_str(), &speaker.layout)) {
            return finalize_with_error(JOC_ERR_LAYOUT_UNSUPPORTED, "speaker_layout_name",
                                       "unknown speaker layout: " + cfg.layout);
        }
        speaker.metadata_offset = cfg.speaker_metadata_offset;
        speaker.handle = ejoc_speaker_renderer_create(speaker.layout.speaker_bitfield);
        if (speaker.handle == nullptr) {
            return finalize_with_error(JOC_ERR_RENDER_FAILED, "render",
                                       "cannot create the speaker renderer");
        }
        // The reference seeds the initial controls from the leading frames, so
        // the first trim element is in effect before its own event arrives.
        ::joc::oamd::OamdTrim initial_trim;
        bool has_initial_trim = false;
        probe_atmos_trim(eac3_path, 64, &initial_trim, &has_initial_trim);
        if (has_initial_trim) {
            const Status seeded = ::joc::speaker::parameters_from_oamd(
                &initial_trim, speaker.layout, &speaker.controls);
            if (!seeded.ok()) {
                ejoc_speaker_renderer_destroy(speaker.handle);
                speaker.handle = nullptr;
                return finalize_with_error(seeded.code(), "render", seeded.message());
            }
            speaker.controls_ready = true;
            // The metadata path needs the programme trim before its own event
            // arrives; the probe above read it from the leading frames.
            speaker.trim = initial_trim;
            speaker.has_trim = true;
            speaker.raw_trim_mode = initial_trim.global_trim_mode;
        }
        bus.emit(JOC_EV_RENDERER_INITIALIZED, JOC_STAGE_RENDER, JOC_LOG_INFO,
                 fmt("speaker renderer: %s, %u channels", speaker.layout.name,
                     speaker.layout.channel_count));
    }

    ::joc::binaural::JochrtfRuntime binaural;
    ::joc::hrtf::RosellaRuntime rosella;
    const bool binaural_enabled = cfg.operation == JOC_OP_BINAURAL;
    const bool rosella_enabled = !cfg.personalized_headphone_path.empty();
    if (binaural_enabled) {
        if (rosella_enabled) {
            ::joc::hrtf::RosellaModel model;
            Status status =
                ::joc::hrtf::load_personalized_headphone(cfg.personalized_headphone_path, &model);
            ::joc::hrtf::RosellaRenderOptions render_options;
            if (cfg.binaural_mode == JOC_BINAURAL_NEAR) {
                render_options.profile = ::joc::hrtf::RosellaProfile::Near;
            } else if (cfg.binaural_mode == JOC_BINAURAL_FAR) {
                render_options.profile = ::joc::hrtf::RosellaProfile::Far;
            }
            render_options.object_delay_samples = cfg.object_delay_samples;
            render_options.tail_seconds = cfg.tail_seconds;
            render_options.bank =
                cfg.rosella_filterbank == JOC_ROSELLA_FILTERBANK_CAPTURED
                    ? ::joc::hrtf::RosellaBankKind::Captured
                    : ::joc::hrtf::RosellaBankKind::Public;
            if (status.ok()) {
                status = rosella.open(model, render_options);
            }
            if (status.ok()) {
                bus.emit(JOC_EV_HRTF_LOADED, JOC_STAGE_RENDER, JOC_LOG_INFO, model.summary());
                bus.emit(JOC_EV_RENDERER_INITIALIZED, JOC_STAGE_RENDER, JOC_LOG_INFO,
                         fmt("Rosella binaural runtime ready (%s filterbank, the first %u "
                             "samples are the filterbank latency)",
                             render_options.bank == ::joc::hrtf::RosellaBankKind::Captured
                                 ? "captured"
                                 : "public",
                             ::joc::hrtf::rosella_bank_latency(render_options.bank)));
            }
            if (!status.ok()) {
                return finalize_with_error(status.code(), "render",
                                           "binaural setup failed: " + status.message());
            }
        }
        if (!rosella_enabled) {
        ::joc::hrtf::Field field;
        ::joc::hrtf::Kernels kernels;
        ::joc::binaural::Profile profile = ::joc::binaural::Profile::Mid;
        Status status = Status::success();
        status = ::joc::hrtf::load_jochrtf(cfg.hrtf_path, &field);
        if (status.ok()) {
            bus.emit(JOC_EV_HRTF_LOADED, JOC_STAGE_RENDER, JOC_LOG_INFO,
                     "compiled HRTF: " + field.source_sha256.substr(0, 16));
        }
        if (status.ok()) {
            status = cfg.kernels_path.empty()
                         ? (kernels = ::joc::hrtf::builtin_kernels(), Status::success())
                         : ::joc::hrtf::load_kernels(cfg.kernels_path, &kernels);
        }
        if (status.ok() && cfg.binaural_mode == JOC_BINAURAL_NEAR) {
            profile = ::joc::binaural::Profile::Near;
        } else if (status.ok() && cfg.binaural_mode == JOC_BINAURAL_FAR) {
            profile = ::joc::binaural::Profile::Far;
        }
        if (status.ok()) {
            ::joc::binaural::RoomConstants room;
            room.enable_early_reflections = cfg.jochrtf_room ? 1u : 0u;
            room.enable_late_room = room.enable_early_reflections;
            status = binaural.open(field, kernels, profile, room);
        }
        if (!status.ok()) {
            return finalize_with_error(status.code(), "render",
                                       "binaural setup failed: " + status.message());
        }
        bus.emit(JOC_EV_RENDERER_INITIALIZED, JOC_STAGE_RENDER, JOC_LOG_INFO,
                 "binaural runtime ready (the first 961 samples are the kernel latency)");
        }
    }

    ::joc::io::AdmBwfWriter adm_writer;
    ::joc::adm::TrajectoryBuilder trajectory(48000, ::joc::timing::kMetadataBlockSamples,
                                             cfg.object_delay_samples);
    const bool adm_enabled = cfg.operation == JOC_OP_ADM_BWF;
    if (adm_enabled) {
        const Status status = adm_writer.open(cfg.output_path);
        if (!status.ok()) {
            return finalize_with_error(status.code(), "output", status.message());
        }
    }

    PcmSpool spool;
    ::joc::io::WavWriter wav_writer;
    std::uint32_t wav_channels = 0;
    bool wav_output = speaker_enabled || binaural_enabled;
    if (wav_output) {
        wav_channels = binaural_enabled ? 2u : static_cast<std::uint32_t>(speaker.layout.channel_count);
        const Status status = spool.open(cfg.output_path + ".spool.f32", wav_channels,
                                         binaural_enabled, cfg.tail_threshold);
        if (!status.ok()) {
            return finalize_with_error(status.code(), "output", status.message());
        }
        bus.emit(JOC_EV_OUTPUT_OPENED, JOC_STAGE_OUTPUT, JOC_LOG_INFO, "output: " + cfg.output_path);
        bus.emit(JOC_EV_OUTPUT_FORMAT_DECIDED, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
                 cfg.output_format == JOC_FORMAT_PCM24 ? "int24 (clip policy applies)"
                                                       : "float32");
    } else {
        bus.emit(JOC_EV_OUTPUT_OPENED, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
                 "output: " + cfg.output_path + " (25-channel RF64 ADM BWF)");
    }

    std::ofstream raw_objects;
    if ((cfg.flags & JOC_TASK_F_KEEP_INTERMEDIATE) != 0u) {
        raw_objects = fs_utf8::open_output(cfg.output_path + ".objects16.f32le");
        if (!raw_objects) {
            return finalize_with_error(JOC_ERR_OUTPUT_OPEN, "output",
                                       "cannot write the objects16 intermediate");
        }
    }

    double dsp_seconds = 0.0;
    double write_seconds = 0.0;        // the writer thread's own write time
    double write_setup_seconds = 0.0;  // the caller's share of the same stage
    double joc_seconds = 0.0;          // the bitstream stage's own time
    std::uint64_t written_samples = 0;
    std::uint64_t file_bytes = 0;
    std::uint32_t output_format_actual = cfg.output_format;
    double peak = 0.0;
    std::uint64_t over_unity = 0;
    std::uint64_t processed = 0;

    FrameRing<JocJob> joc_ring(kBitstreamRingDepth);
    FrameRing<OutputJob> output_ring(kOutputRingDepth);
    StopFlag stop;
    FailureBoard failures;
    WriteProgress write_progress;
    std::thread producer;
    std::thread writer;
    StageJoiner joiner(&joc_ring, &output_ring, &stop, &producer, &writer);
    // ---- stage 1: read aligned PCM and metadata, then rebuild objects ---- //
    producer = std::thread([&]() {
        std::uint64_t produced = 0;
        double seconds = 0.0;
        JocJob job;
        audio::CorePcmFrame pcm;
        try {
            while (produced < total_frames && !stop.requested()) {
                const auto stage_started = Clock::now();
                auto status = read_metadata(input, rebuilder);
                bool eof = false;
                if (status.ok()) { status = backend.read(pcm, eof); }
                if (status.ok() && eof) {
                    status = Status::fail(JOC_ERR_INPUT_FORMAT, "decode", "early core PCM EOF");
                }
                if (status.ok()) { status = rebuilder.rebuild(pcm, job.audio); }
                if (!status.ok()) {
                    failures.record(produced, StageRank::kJoc, status.code(), status.stage(),
                                    "frame " + std::to_string(produced) + ": " + status.message());
                    break;
                }
                job.index = job.audio.pts_samples / job.audio.frame_samples;
                job.objects = rebuilder.stats().last_object_count;
                job.clipgain = rebuilder.stats().last_clipgain;
                seconds += std::chrono::duration<double>(Clock::now() - stage_started).count();
                if (!joc_ring.push(&job)) { break; }
                ++produced;
            }
        } catch (...) {
            // On the calling thread this would have propagated out of run(); on a
            // stage thread it has to become a failure, or the thread terminates.
            failures.record(produced, StageRank::kJoc, JOC_ERR_OUT_OF_MEMORY, "joc",
                            "the bitstream stage ran out of memory at frame " +
                                std::to_string(produced));
        }
        joc_seconds = seconds;
        joc_ring.close();
    });

    // ---- stage 3: the output, on its own thread --------------------------- //
    // The serial loop's write section, verbatim apart from its error paths.
    writer = std::thread([&]() {
        OutputJob job;
        std::vector<float> interleaved;
        double seconds = 0.0;
        try {
            while (output_ring.pop(&job)) {
                const auto write_started = Clock::now();
                Status status = Status::success();
                if (raw_objects.is_open() && !job.objects16.empty()) {
                    // 16 objects, interleaved per sample, exactly like the reference
                    // intermediate (frame_count, 1536, 16) float32.
                    interleaved.resize(static_cast<std::size_t>(JOC_OUTPUT_CHANNELS) *
                                       JOC_FRAME_SAMPLES);
                    for (std::size_t sample = 0; sample < JOC_FRAME_SAMPLES; ++sample) {
                        for (std::size_t channel = 0; channel < JOC_OUTPUT_CHANNELS; ++channel) {
                            interleaved[sample * JOC_OUTPUT_CHANNELS + channel] =
                                job.objects16[channel * JOC_FRAME_SAMPLES + sample];
                        }
                    }
                    raw_objects.write(reinterpret_cast<const char*>(interleaved.data()),
                                      static_cast<std::streamsize>(interleaved.size() *
                                                                   sizeof(float)));
                }
                if (adm_enabled && !job.objects16.empty()) {
                    for (std::size_t i = 0; i < job.fixed_bed.size(); ++i) {
                        double xyz[3]{};
                        if (joc::bed_channel_adm_position(job.fixed_bed[i], xyz)) {
                            trajectory.set_fixed_position(static_cast<int>(i) + 1,
                                                          xyz[0], xyz[1], xyz[2]);
                        }
                    }
                    trajectory.submit_frame(static_cast<std::int64_t>(job.index),
                                            job.has_update ? &job.update : nullptr,
                                            job.outer_offset);
                    status = adm_writer.write_objects16(job.objects16.data());
                } else if (speaker_enabled && !job.dsp.empty()) {
                    interleaved.resize(job.dsp.size());
                    for (std::size_t index = 0; index < job.dsp.size(); ++index) {
                        interleaved[index] = static_cast<float>(job.dsp[index]);
                    }
                    status = spool.write(interleaved.data(), JOC_FRAME_SAMPLES);
                } else if (binaural_enabled && !job.dsp.empty()) {
                    interleaved.resize(job.dsp.size());
                    for (std::size_t index = 0; index < job.dsp.size(); ++index) {
                        interleaved[index] = static_cast<float>(job.dsp[index]);
                    }
                    status = spool.write(interleaved.data(), job.dsp.size() / 2u);
                }
                seconds += std::chrono::duration<double>(Clock::now() - write_started).count();
                if (!status.ok()) {
                    failures.record(job.index, StageRank::kWrite, status.code(), status.stage(),
                                    status.message());
                    break;
                }
                write_progress.complete(job.index);
            }
        } catch (...) {
            failures.record(job.index, StageRank::kWrite, JOC_ERR_OUT_OF_MEMORY, "output",
                            "the output stage ran out of memory at frame " +
                                std::to_string(job.index));
        }
        write_seconds = seconds;
        write_progress.finish();
        // Released whether the writer finished or failed, so the calling thread
        // can never be left waiting for a frame that will not be written.
        output_ring.abort();
    });

    // ---- stage 2: the DSP, on the calling thread -------------------------- //
    JocJob frame;
    OutputJob pending;
    StageFailure pending_failure;
    bool failed = false;
    for (;;) {
        if (!joc_ring.pop(&frame)) {
            // The producer finished the stream -- or failed, which the shutdown
            // below and the failure board decide.
            break;
        }
        // A stage that already failed on an earlier frame stops the run here,
        // which is where the serial loop would have stopped.
        if (failures.before(frame.index, &pending_failure)) {
            failed = true;
            break;
        }
        if (cancelled(cfg)) {
            // Stop and join both stages before the ADM writer is aborted, so
            // nothing can still be writing when the abort runs.
            joiner.shutdown(true);
            if (adm_enabled) {
                adm_writer.abort();
            }
            if (out != nullptr) {
                out->status = JOC_TASK_CANCELLED;
                out->error_code = static_cast<std::uint32_t>(JOC_ERR_CANCELLED);
                out->input_frames = processed;
                out->t_total = std::chrono::duration<double>(Clock::now() - started).count();
            }
            bus.emit(JOC_EV_TASK_CANCELLED, JOC_STAGE_DONE, JOC_LOG_WARNING,
                     "cancelled at frame " + std::to_string(processed), JOC_ERR_CANCELLED);
            return Status::fail(JOC_ERR_CANCELLED, stage::kOutput, "task cancelled");
        }

        // The bitstream stage already rebuilt this frame.  The trace event stays
        // here, on the thread that owns the event sink, in the same place it had
        // in the serial loop: after the rebuild, before the DSP.
        bus.emit(JOC_EV_JOC_FRAME_STATS, JOC_STAGE_JOC, JOC_LOG_TRACE,
                 fmt("frame %llu objects=%u clipgain=%.6f",
                     static_cast<unsigned long long>(frame.index),
                     static_cast<unsigned>(frame.objects), frame.clipgain));

        // Translate the shared scene at the boundary of the existing renderers.
        // Only the writer touches the ADM trajectory, including fixed positions.
        pending.fixed_bed.clear();
        auto& audio = frame.audio;
        oamd::OamdUpdate update;
        if (audio.metadata) {
            update = oamd::make_update(std::move(*audio.metadata));
            if (!bed_positions_ready) {
                const auto bed = joc::scene_bed_layout(update.frame_state.program);
                if (bed.present) {
                    bed_positions_ready = true;
                    bus.emit(JOC_EV_RENDERER_INITIALIZED, JOC_STAGE_RENDER, JOC_LOG_INFO,
                             fmt("bed layout: %s (%u bed channels)",
                                 *bed.name ? bed.name : "custom",
                                 static_cast<unsigned>(bed.channels.size())));
                }
                if (bed.bed_only) {
                    for (std::size_t slot = 0; slot < bed.channels.size() &&
                                               slot < JOC_MAX_OBJECTS; ++slot) {
                        const auto channel = bed.channels[slot];
                        if (adm_enabled) {
                            pending.fixed_bed.push_back(channel);
                        } else if (speaker_enabled) {
                            auto* q15 = speaker.bed_positions[slot];
                            speaker.bed_override[slot] = joc::layout_bed_anchor(
                                speaker.layout.out_ch_config, channel, q15) ||
                                joc::bed_channel_q15(channel, q15);
                        } else {
                            double xyz[3]{};
                            if (joc::bed_channel_adm_position(channel, xyz)) {
                                const int id = static_cast<int>(slot) + 1;
                                if (rosella_enabled) { rosella.set_fixed_position(id, xyz); }
                                else { binaural.set_fixed_position(id, xyz); }
                            }
                        }
                    }
                }
            }
        }
        const auto* metadata = audio.metadata ? &update : nullptr;

        // The DSP and the output write are timed apart: the DSP dominates the
        // frame loop, so charging it to the write made that number meaningless.
        double frame_dsp_seconds = 0.0;
        if (!adm_enabled) {
            // ADM has no DSP stage (objects16 goes straight into the BWF), so it
            // must not be charged any DSP time at all.
            const auto dsp_started = Clock::now();
            if (speaker_enabled) {
                std::string speaker_error;
                const Status stepped = ::joc::speaker::step(
                    &speaker, audio.pcm_planar, metadata,
                    &speaker_error);
                if (!stepped.ok()) {
                    failures.record(frame.index, StageRank::kDsp, stepped.code(), "render",
                                    "frame " + std::to_string(frame.index) + ": " + speaker_error);
                    failed = true;
                }
            } else {
                const Status submitted =
                    rosella_enabled
                        ? rosella.submit_frame(audio.pcm_planar.data(),
                                               metadata,
                                               static_cast<std::int64_t>(frame.index),
                                               audio.outer_offset,
                                               static_cast<std::int64_t>(audio.object_delay_samples))
                        : binaural.submit_frame(audio.pcm_planar.data(),
                                                metadata,
                                                static_cast<std::int64_t>(frame.index),
                                                audio.outer_offset,
                                                static_cast<std::int64_t>(
                                                    audio.object_delay_samples));
                if (!submitted.ok()) {
                    failures.record(frame.index, StageRank::kDsp, submitted.code(), "render",
                                    "frame " + std::to_string(frame.index) + ": " +
                                        submitted.message());
                    failed = true;
                }
            }
            frame_dsp_seconds = std::chrono::duration<double>(Clock::now() - dsp_started).count();
            dsp_seconds += frame_dsp_seconds;
        }
        if (failed) {
            break;
        }

        // Hand the rendered frame to the writer.  The job owns its payload, so the
        // DSP can start the next frame while this one is still being written; the
        // bounded ring is what limits how far ahead that can run.
        const auto write_started = Clock::now();
        pending.index = frame.index;
        pending.objects16.clear();
        pending.dsp.clear();
        pending.dsp_frames = 0;
        pending.has_update = false;
        pending.outer_offset = 0;
        if (adm_enabled) {
            // objects16 goes straight into the BWF, so the writer owns it now.
            pending.objects16.swap(audio.pcm_planar);
            pending.update = std::move(update);
            pending.has_update = metadata != nullptr;
            pending.outer_offset = audio.outer_offset;
        } else {
            if (raw_objects.is_open()) {
                // --keep-raw interleaves objects16 for every operation.
                pending.objects16.swap(audio.pcm_planar);
            }
            if (speaker_enabled) {
                pending.dsp = speaker.output;
                pending.dsp_frames = JOC_FRAME_SAMPLES;
            } else {
                if (rosella_enabled) {
                    rosella.take_output(&pending.dsp);
                } else {
                    binaural.take_output(&pending.dsp);
                }
                pending.dsp_frames = pending.dsp.size() / 2u;
            }
        }
        // The spool accounting is known as soon as the frame is rendered, so the
        // progress line reports exactly what the serial loop reported without
        // waiting for the write itself.
        const std::uint64_t frame_samples =
            (adm_enabled || speaker_enabled) ? static_cast<std::uint64_t>(JOC_FRAME_SAMPLES)
                                             : static_cast<std::uint64_t>(pending.dsp_frames);
        write_setup_seconds +=
            std::chrono::duration<double>(Clock::now() - write_started).count();
        if (!output_ring.push(&pending)) {
            // The writer stopped; it recorded the failure that stopped it.
            failures.earliest(&pending_failure);
            failed = true;
            break;
        }
        written_samples += frame_samples;

        ++processed;
        if (cfg.progress_interval != 0u && processed % cfg.progress_interval == 0u) {
            // The serial loop printed this line after that frame's write, so wait
            // for the writer to reach the frame first: the line, and any write
            // failure hiding behind it, is then exactly the serial one.  One
            // handoff per progress interval, so the overlap is not given back.
            write_progress.wait_for(processed - 1u);
            if (failures.before(processed, &pending_failure)) {
                failed = true;
                break;
            }
            bus.progress(processed, processed * static_cast<std::uint64_t>(JOC_FRAME_SAMPLES),
                         written_samples, file_bytes,
                         static_cast<double>(written_samples) / 48000.0);
            bus.emit(JOC_EV_OAMD_STATS, JOC_STAGE_METADATA, JOC_LOG_DEBUG,
                     fmt("oamd payloads=%llu transitions=%llu",
                         static_cast<unsigned long long>(binaural_enabled
                                                             ? binaural.timeline().payload_count()
                                                             : 0ull),
                         static_cast<unsigned long long>(binaural_enabled
                                                             ? binaural.timeline()
                                                                   .transition_count()
                                                             : 0ull)));
        }
    }

    if (failed) {
        // The calling thread stopped the run -- its own failure, or one an
        // earlier frame's stage already recorded.  Stop both stages and drop
        // whatever is still queued; the board holds the earliest failure, which
        // is the one the serial loop would have reported.
        joiner.shutdown(true);
        StageFailure reported = pending_failure;
        if (!failures.earliest(&reported) && !reported.valid) {
            // Unreachable: a stage always records before it stops.  A lost error
            // would be worse than a synthetic one, so the code stays non-zero.
            reported.valid = true;
            reported.code = JOC_ERR_INTERNAL;
            reported.stage_text = "output";
            reported.message = "the render pipeline stopped without reporting a failure";
        }
        return finalize_with_error(reported.code, reported.stage_text, reported.message);
    }
    // Normal end: the producer closed its ring, so let the writer drain the last
    // frames and join it.  Every in-loop write is finished before the finalize
    // (tail flush, spool -> WAV, SHA-256, report) looks at the output.
    joiner.shutdown(false);
    const auto& stats = rebuilder.stats();
    if (stats.missing_joc_frames != 0u) {
        bus.warning(std::to_string(stats.missing_joc_frames) +
                    " audio frame(s) carried no JOC payload; delayed core before initial "
                    "lock, previous matrices held after lock");
    }
    if (stats.objects_clamped_frames != 0u) {
        bus.warning(std::to_string(stats.objects_clamped_frames) +
                    " audio frame(s) declared more than 15 objects; the count was clamped "
                    "to 15 and the frame took the invalid-frame path");
    }
    if (stats.bad_parameter_band_frames != 0u) {
        bus.warning(std::to_string(stats.bad_parameter_band_frames) +
                    " audio frame(s) declared an unknown JOC parameter-band count; the "
                    "frame took the invalid-frame path");
    }
    if (stats.bad_offset_ts_frames != 0u) {
        bus.warning(std::to_string(stats.bad_offset_ts_frames) +
                    " audio frame(s) carried an invalid JOC offset_ts value; the frame "
                    "took the invalid-frame path");
    }
    if (stats.trailing_data_frames != 0u) {
        bus.warning(std::to_string(stats.trailing_data_frames) +
                    " audio frame(s) carried JOC data after the byte-alignment padding; "
                    "the frame took the invalid-frame path");
    }
    if (stats.truncated_joc_frames != 0u) {
        bus.warning(std::to_string(stats.truncated_joc_frames) +
                    " audio frame(s) carried a JOC payload that ends inside joc_data; "
                    "the frame took the invalid-frame path and held the previous matrices");
    }
    if (stats.extra_container_frames != 0u) {
        bus.warning(std::to_string(stats.extra_container_frames) +
                    " audio frame(s) carried a second EMDF container; the container whose OAMD "
                    "and JOC payloads share a group id (and whose JOC payload parses) was used");
    }
    if (stats.chanmap_pair_mismatch_frames != 0u) {
        bus.warning(std::to_string(stats.chanmap_pair_mismatch_frames) +
                    " audio frame(s): the chanmap declares a different extra pair than "
                    "joc_dmx_config_idx; the bed mapping follows the chanmap");
    }
    StageFailure recorded;
    if (failures.earliest(&recorded)) {
        return finalize_with_error(recorded.code, recorded.stage_text, recorded.message);
    }

    // The stages overlap now, so t_render can no longer be "the frame loop minus
    // the renderer and the disk": that difference is whatever the DSP left over,
    // not the JOC stage's time.  The fields keep their meaning and are measured
    // where the work happens -- t_render is the bitstream stage's own time (read
    // + decode + JOC rebuild, with no waiting for the other stages), and t_write
    // is the output stage's own time: the writer thread's writes plus the
    // caller's assembly of the jobs it writes.
    const double t_render = joc_seconds;
    write_seconds += write_setup_seconds;

    // The finalize (tail drain, spool -> WAV conversion, writer finalize) is disk
    // work, so it is added to the file-write total rather than left untimed.
    const auto finalize_started = Clock::now();
    bus.stage(JOC_STAGE_OUTPUT, "finalizing the output");
    std::string failure;
    if (adm_enabled) {
        std::vector<::joc::adm::Track> tracks;
        const Status built = trajectory.build(
            static_cast<std::int64_t>(processed) * static_cast<std::int64_t>(JOC_FRAME_SAMPLES),
            cfg.trajectory_mode == JOC_TRAJECTORY_DENSE64 ? ::joc::adm::TrajectoryMode::Dense64
                                                          : ::joc::adm::TrajectoryMode::Compact,
            &tracks);
        if (!built.ok()) {
            failure = built.message();
        } else {
            const double duration_sec =
                static_cast<double>(processed) * static_cast<std::int64_t>(JOC_FRAME_SAMPLES) / 48000.0;
            const std::string axml =
                ::joc::adm::build_axml(tracks, duration_sec, 48000,
                                       adm_trim_present ? &adm_trim : nullptr);
            const std::string chna = ::joc::adm::build_chna();
            std::string dbmd;
            const ::joc::adm::BinauralMode mode =
                static_cast<::joc::adm::BinauralMode>(cfg.adm_binaural_mode);
            const Status dbmd_status = ::joc::adm::build_dbmd(
                ::joc::io::AdmBwfWriter::kChannels, mode, &dbmd,
                adm_trim_present ? &adm_trim : nullptr);
            if (!dbmd_status.ok()) {
                failure = dbmd_status.message();
            } else {
                const Status finalized = adm_writer.finalize(axml, chna, dbmd);
                if (!finalized.ok()) {
                    failure = finalized.message();
                } else if (out != nullptr) {
                    out->oamd_payloads = 0;
                    for (const ::joc::adm::Track& track : tracks) {
                        out->oamd_transitions += track.blocks.size();
                    }
                }
            }
        }
        if (!failure.empty()) {
            adm_writer.abort();
            return finalize_with_error(JOC_ERR_OUTPUT_WRITE, "output", failure);
        }
        written_samples = processed * static_cast<std::uint64_t>(JOC_FRAME_SAMPLES);
        output_format_actual = JOC_FORMAT_PCM24;
    } else {
        const std::uint64_t program_samples = written_samples;
        if (binaural_enabled) {
            std::vector<double> tail;
            const Status drained_tail =
                rosella_enabled
                    ? rosella.finish(rosella.finish_capacity(cfg.tail_seconds), &tail)
                    : binaural.finish(binaural.finish_capacity(cfg.tail_seconds), &tail);
            if (!drained_tail.ok()) {
                return finalize_with_error(drained_tail.code(), "output",
                                           drained_tail.message());
            }
            const std::size_t samples = tail.size() / 2u;
            std::vector<float> interleaved(tail.size());
            for (std::size_t index = 0; index < tail.size(); ++index) {
                interleaved[index] = static_cast<float>(tail[index]);
            }
            bus.emit(JOC_EV_OUTPUT_STATS, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
                     fmt("binaural: %llu programme samples + %llu tail samples = %llu total",
                         static_cast<unsigned long long>(program_samples),
                         static_cast<unsigned long long>(samples),
                         static_cast<unsigned long long>(program_samples + samples)));
            const Status written = spool.write(interleaved.data(), samples);
            if (!written.ok()) {
                return finalize_with_error(written.code(), "output", written.message());
            }
        }
        // The spool holds float32; the final format is decided now that the peak
        // is known, then the requested WAV is written from it.
        const std::uint64_t keep = spool.kept(program_samples);
        std::uint32_t actual_format = cfg.output_format;
        const Status decided =
            decide_output_format(cfg, &bus, spool.peak(), spool.clipped(), &actual_format);
        if (!decided.ok()) {
            return finalize_with_error(decided.code(), decided.stage(), decided.message());
        }
        if (keep != spool.position()) {
            bus.emit(JOC_EV_OUTPUT_STATS, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
                     fmt("tail trimmed: %llu -> %llu samples (threshold %.3g)",
                         static_cast<unsigned long long>(spool.position()),
                         static_cast<unsigned long long>(keep), cfg.tail_threshold));
        }
        const io::SampleFormat format = actual_format == JOC_FORMAT_PCM24
                                            ? io::SampleFormat::Int24
                                            : io::SampleFormat::Float32;
        Status status = wav_writer.open(cfg.output_path, wav_channels, 48000, format, keep);
        if (status.ok()) {
            // Report on the same cadence as the render loop, so one knob
            // (`--progress-every`, default 1000 frames) governs both.  The frame
            // field stays in E-AC-3 frames so the frontend's "frame/total" keeps
            // its meaning (and stays monotone).
            const std::uint64_t quantum =
                static_cast<std::uint64_t>(cfg.progress_interval) * JOC_FRAME_SAMPLES;
            std::uint64_t last_reported = 0u;
            status = spool.copy_to(&wav_writer, keep, [&](std::uint64_t done, std::uint64_t total) {
                if (quantum == 0u || (done != total && done < last_reported + quantum)) {
                    return;
                }
                last_reported = done;
                const std::uint64_t frames =
                    std::min<std::uint64_t>(processed, done / JOC_FRAME_SAMPLES);
                bus.progress(frames, done, done, 0u, static_cast<double>(done) / 48000.0);
            });
        }
        if (status.ok()) {
            status = wav_writer.finalize();
        }
        if (!status.ok()) {
            return finalize_with_error(status.code(), "output", status.message());
        }
        written_samples = keep;
        peak = spool.peak();
        over_unity = spool.clipped();
        output_format_actual = actual_format;
    }
    spool.close();
    if (raw_objects.is_open()) {
        raw_objects.close();
        bus.emit(JOC_EV_OUTPUT_STATS, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
                 "objects16 intermediate: " + cfg.output_path + ".objects16.f32le");
    }
    const double finalize_seconds =
        std::chrono::duration<double>(Clock::now() - finalize_started).count();

    std::error_code size_error;
    file_bytes = fs_utf8::file_size(cfg.output_path, size_error);
    std::string digest;
    if ((cfg.flags & JOC_TASK_F_SKIP_SHA256) == 0u) {
        std::ifstream output = fs_utf8::open_input(cfg.output_path);
        if (output) {
            crypto::Sha256 hash;
            std::vector<char> block(1u << 20);
            for (;;) {
                output.read(block.data(), static_cast<std::streamsize>(block.size()));
                const std::streamsize count = output.gcount();
                if (count <= 0) {
                    break;
                }
                hash.update(block.data(), static_cast<std::size_t>(count));
            }
            digest = hash.finish_hex();
        }
    }
    if (out != nullptr) {
        out->status = JOC_TASK_OK;
        out->error_code = 0;
        out->input_frames = processed;
        out->output_samples = written_samples;
        out->duration_sec = static_cast<double>(processed) * static_cast<std::int64_t>(JOC_FRAME_SAMPLES) / 48000.0;
        out->output_format_actual = output_format_actual;
        out->output_peak = peak;
        out->output_over_unity_values = over_unity;
        out->output_file_bytes = file_bytes;
        std::snprintf(out->output_sha256, sizeof(out->output_sha256), "%s", digest.c_str());
        out->oamd_payloads = binaural_enabled ? binaural.timeline().payload_count() : out->oamd_payloads;
        out->oamd_transitions =
            binaural_enabled ? binaural.timeline().transition_count() : out->oamd_transitions;
        out->t_decode_bed = t_decode;
        out->t_render = t_render;
        out->t_write = write_seconds;
        out->t_render_dsp = dsp_seconds;
        out->t_write_file = write_seconds + finalize_seconds;
        out->t_total = std::chrono::duration<double>(Clock::now() - started).count();
    }
    if (speaker.handle != nullptr) {
        ejoc_speaker_renderer_destroy(speaker.handle);
        speaker.handle = nullptr;
    }
    bus.emit(JOC_EV_OUTPUT_FINALIZED, JOC_STAGE_OUTPUT, JOC_LOG_INFO,
             fmt("%s (%llu bytes, sha256 %s)", cfg.output_path.c_str(),
                 static_cast<unsigned long long>(file_bytes),
                 digest.empty() ? "skipped" : digest.substr(0, 16).c_str()));
    bus.emit(JOC_EV_TASK_COMPLETED, JOC_STAGE_DONE, JOC_LOG_INFO,
             fmt("done: %llu frames, %llu output samples, %.2f s wall clock",
                 static_cast<unsigned long long>(processed),
                 static_cast<unsigned long long>(written_samples),
                 std::chrono::duration<double>(Clock::now() - started).count()));
    return Status::success();
}

Status result_to_json(const joc_task_result& result, std::string* out) {
    if (out == nullptr) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kOutput, "null output");
    }
    // The string fields are escaped, so a Windows path or a quote in an error
    // message still leaves the document valid JSON.
    *out = json::pretty_object({
        {"status", std::to_string(result.status)},
        {"error_code", std::to_string(result.error_code)},
        {"error_stage", json::quote(result.error_stage)},
        {"error_message", json::quote(result.error_message)},
        {"input_frames", std::to_string(result.input_frames)},
        {"output_samples", std::to_string(result.output_samples)},
        {"duration_sec", fmt("%.6f", result.duration_sec)},
        {"output_format_actual", std::to_string(result.output_format_actual)},
        {"output_peak", fmt("%.9g", result.output_peak)},
        {"output_over_unity_values", std::to_string(result.output_over_unity_values)},
        {"output_file_bytes", std::to_string(result.output_file_bytes)},
        {"output_sha256", json::quote(result.output_sha256)},
        {"oamd_payloads", std::to_string(result.oamd_payloads)},
        {"oamd_transitions", std::to_string(result.oamd_transitions)},
        {"t_decode_bed", fmt("%.6f", result.t_decode_bed)},
        {"t_render", fmt("%.6f", result.t_render)},
        {"t_write", fmt("%.6f", result.t_write)},
        {"t_render_dsp", fmt("%.6f", result.t_render_dsp)},
        {"t_write_file", fmt("%.6f", result.t_write_file)},
        {"t_total", fmt("%.6f", result.t_total)},
    });
    return Status::success();
}

}  // namespace joc::task
