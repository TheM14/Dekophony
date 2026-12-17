// dekophony -- E-AC-3 JOC master export or rendering from JOC and WAV inputs.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "foundation/fs_utf8.h"
#include "platform.h"
#include "multichannel/render_wav.h"
#include "dekophony_core.h"
#include "api/frontend_io.h"

namespace {

namespace fs = std::filesystem;
namespace fs_utf8 = dekophony::fs_utf8;

constexpr double kRate = 48000.0;
constexpr int kFrameSamples = 1536;

struct Options {
    std::string input;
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
    std::string ffmpeg;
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
    bool help = false;
    bool version = false;
};

const char* kLayoutChoices =
    "2.0 3.1 4.0 5.1 7.1 5.1.2 5.1.4 7.1.2 7.1.4 9.1.4 9.1.6 6.0";

void print_usage() {
    std::printf(
        "usage: dekophony [options] input\n"
        "  -h, --help            显示本帮助\n"
        "  --version             显示版本并退出\n"
        "\n"
        DEKOPHONY_PRODUCT_NAME "：E-AC-3 JOC → ADM BWF、DAMF、扬声器 WAV 或双耳 WAV\n"
        "\n"
        "位置参数:\n"
        "  input                 输入 .m4a/.eac3/.ec3 或普通多声道 .wav\n"
        "\n"
        "多声道 WAV（默认双耳，也可指定 --speaker-layout）:\n"
        "  --input-layout L      输入 auto|2.0|5.1|7.1，默认按声道数推断\n"
        "  --list-input-layouts  列出输入布局并退出\n"
        "  --output-rate R       输出采样率，默认 48000，input 保持输入采样率，也可指定 Hz\n"
        "                        内部渲染为 48 kHz，WAV 的两项元数据偏移默认为 0\n"
        "\n"
        "模式（JOC 默认输出 ADM BWF）:\n"
        "  --damf                导出 .atmos、.atmos.audio 和 .atmos.metadata\n"
        "  --bed-layout L        导出 Bed 可选 5.1、7.1、7.1.2，DAMF 还支持 0.1\n"
        "                        ADM BWF 默认 5.1，DAMF 默认 0.1（仅 LFE）\n"
        "                        两种母版固定为 48 kHz、24 位 PCM，采样峰值 > 1 时全局衰减至 -0.1 dBFS\n"
        "  --speaker-layout L    直接扬声器渲染布局，例如 2.0、5.1、6.0、7.1.2\n"
        "                        可选值: %s\n"
        "  --binaural            使用 Rosella Binaural Renderer 渲染双耳 WAV\n"
        "\n"
        "输出:\n"
        "  -o, --output PATH     输出文件；默认 output/<名称>.adm.wav、.atmos、\n"
        "                        output/<名称>.<布局>.wav 或 output/<名称>.binaural.wav\n"
        "  --speaker-output PATH 扬声器 WAV 路径；仅与 --speaker-layout 一起使用\n"
        "  --binaural-output PATH 双耳 WAV 路径；仅与 --binaural 一起使用\n"
        "  --speaker-format F    扬声器 WAV 格式 float32|int24，默认 float32\n"
        "  --binaural-format F   双耳 WAV 格式 float32|int24，默认 float32\n"
        "  --clip-action A       仅直接渲染的 int24 WAV，ask|continue|float32|abort，默认 ask\n"
        "\n"
        "渲染:\n"
        "  --speaker-metadata-offset N  扬声器渲染 metadata 相对帧偏移，JOC 默认 1473 samples\n"
        "  --binaural-mode M     双耳渲染模式 off|near|mid|far，默认 mid\n"
        "                        导出 ADM BWF 和 DAMF 时，对象和声床声道共用此设置，LFE 固定为 off\n"
        "                        仅导出母版时可选择 off\n"
        "                        DAMF 的 mid 写为 undefined，由接收端选择默认模式\n"
        "  --personalized-headphone [PATH]  Rosella 个性化模型，默认 "
        "HRTF/binaural.personalized_headphone\n"
        "  --rosella-filterbank N  Rosella 模型滤波器组：1=13 taps/6 slots（默认），\n"
        "                        2=11 taps/3 slots\n"
        "  --binaural-tail-seconds S    双耳尾声上限，JOC 默认 5 秒，WAV 默认 2 秒\n"
        "  --binaural-tail-threshold T  JOC 双耳尾声裁切阈值，默认 1e-8\n"
        "  --binaural-chunk-frames N    兼容参数，当前每批固定 98304 点\n"
        "  --gain-db X           增益 dB，默认 0，母版导出时在峰值检测前应用\n"
        "  --duration S          只处理开头指定秒数\n"
        "  --object-delay-samples N     对象 PCM/OAMD 时间补偿，JOC 默认 1473 samples\n"
        "  --trajectory-mode M   ADM 对象轨迹表示 compact|dense64，默认 compact\n"
        "\n"
        "输入与解码:\n"
        "  --ffmpeg PATH         ffmpeg 可执行文件；本选项优先，默认先取 FFMPEG 环境变量，\n"
        "                        再在 PATH 中查找\n"
        "  --eac3-drc-scale X    E-AC-3 解码器 -drc_scale，0=关闭码流 dynrng，默认 0\n"
        "  --eac3-target-level N E-AC-3 解码器 -target_level，0=不施加，默认 0\n"
        "  --backend B           JOC/扬声器 DSP 后端 auto|native\n"
        "  --native-threads N    JOC 重建总线程数（含调用线程），默认 1，超过 15 按 15 处理\n"
        "\n"
        "诊断:\n"
        "  --print-metadata M    诊断元数据输出 none|summary|frames，默认 none\n"
        "  --metadata-json PATH  元数据汇总 JSON 路径\n"
        "  --metadata-only       解析/打印元数据后退出\n"
        "  --keep-raw            额外保留 16ch f32le 对象中间文件（母版衰减前）\n"
        "  --skip-sha256         跳过最终文件 SHA-256 全量复扫\n"
        "  --progress-every N    进度输出间隔，默认 1000 帧（渲染与收尾写盘同一节奏）\n"
        "\n"
        "文件与运行选项:\n"
        "  --bed PATH            已解码的 6 或 8 通道 float32 PCM；给出后不调用 ffmpeg 解码\n"
        "  --work-dir DIR        临时目录\n"
        "  --report-json PATH    JOC 任务结果 JSON 路径；默认 <输出>.report.json\n"
        "  --dry-run             只校验配置\n"
        "  --quiet               只输出警告与错误\n",
        kLayoutChoices);
}

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

std::string require_value(const std::vector<std::string>& arguments, int* index) {
    if (static_cast<std::size_t>(*index) + 1u >= arguments.size()) {
        fail("argument " + arguments[static_cast<std::size_t>(*index)] +
             ": expected one argument");
    }
    return arguments[static_cast<std::size_t>(++(*index))];
}

double to_double(const std::string& text, const char* name) {
    try {
        std::size_t used = 0;
        const double value = std::stod(text, &used);
        if (used != text.size()) {
            fail(std::string(name) + ": invalid float value: " + text);
        }
        return value;
    } catch (const std::exception&) {
        fail(std::string(name) + ": invalid float value: " + text);
    }
}

long long to_int(const std::string& text, const char* name) {
    try {
        std::size_t used = 0;
        const long long value = std::stoll(text, &used);
        if (used != text.size()) {
            fail(std::string(name) + ": invalid int value: " + text);
        }
        return value;
    } catch (const std::exception&) {
        fail(std::string(name) + ": invalid int value: " + text);
    }
}

void check_choice(const std::string& value, const char* name,
                  std::initializer_list<const char*> allowed) {
    for (const char* candidate : allowed) {
        if (value == candidate) {
            return;
        }
    }
    std::string list;
    for (const char* candidate : allowed) {
        list += list.empty() ? candidate : (", " + std::string(candidate));
    }
    fail(std::string(name) + ": invalid choice: '" + value + "' (choose from " + list + ")");
}

void configure_input(Options* options, const std::set<std::string>& supplied) {
    auto ext = fs_utf8::from_path(fs_utf8::to_path(options->input).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    options->wav = ext == ".wav" || ext == ".wave" || supplied.contains("--input-layout");
    if (!options->wav) {
        if (supplied.contains("--output-rate")) { fail("--output-rate requires WAV input"); }
        return;
    }
    if (supplied.contains("--speaker-layout") && options->speaker_layout.empty()) {
        fail("--speaker-layout cannot be empty");
    }
    if (options->speaker_metadata_offset > kFrameSamples) {
        fail("--speaker-metadata-offset exceeds the WAV processing block");
    }
    for (const char* arg : {"--damf", "--bed-layout", "--bed", "--ffmpeg", "--eac3-drc-scale",
                            "--eac3-target-level", "--trajectory-mode", "--metadata-dir",
                            "--metadata-cache", "--metadata-backend", "--metadata-only",
                            "--print-metadata", "--metadata-json", "--keep-raw", "--work-dir",
                            "--report-json", "--skip-sha256", "--progress-every", "--native-threads",
                            "--native-library", "--binaural-tail-threshold", "--binaural-chunk-frames"}) {
        if (supplied.contains(arg)) { fail(std::string(arg) + " is unavailable for WAV input"); }
    }
    // A WAV source knows the positions at sample zero. Keep the previous
    // two-second tail setting unless the caller selects a different duration.
    if (options->speaker_layout.empty()) { options->binaural = true; }
    if (!supplied.contains("--speaker-metadata-offset")) { options->speaker_metadata_offset = 0; }
    if (!supplied.contains("--object-delay-samples")) { options->object_delay_samples = 0; }
    if (!supplied.contains("--binaural-tail-seconds")) { options->binaural_tail_seconds = 2.0; }
    for (const char* arg : {"--speaker-format", "--speaker-metadata-offset"}) {
        if (options->binaural && supplied.contains(arg)) {
            fail(std::string(arg) + " requires --speaker-layout");
        }
    }
    for (const char* arg : {"--binaural-format", "--binaural-mode",
                            "--binaural-tail-seconds", "--object-delay-samples"}) {
        if (!options->binaural && supplied.contains(arg)) {
            fail(std::string(arg) + " requires binaural output");
        }
    }
}

void parse_args(const std::vector<std::string>& arguments, Options* options) {
    std::vector<std::string> positional;
    std::set<std::string> supplied;
    const int argc = static_cast<int>(arguments.size());
    for (int index = 1; index < argc; ++index) {
        std::string arg = arguments[static_cast<std::size_t>(index)];
        // Accept the former WAV utility's spellings in the same argument parser.
        if (arg == "--layout") { arg = "--input-layout"; }
        else if (arg == "--list-layouts") { arg = "--list-input-layouts"; }
        else if (arg == "--model") { arg = "--personalized-headphone"; }
        else if (arg == "--mode") { arg = "--binaural-mode"; }
        else if (arg == "--filterbank") { arg = "--rosella-filterbank"; }
        else if (arg == "--tail-seconds") { arg = "--binaural-tail-seconds"; }
        if (arg.starts_with("--")) { supplied.insert(arg); }
        if (arg == "-h" || arg == "--help") { options->help = true; }
        else if (arg == "--version") { options->version = true; }
        else if (arg == "--list-input-layouts") { options->list_input_layouts = true; }
        else if (arg == "--input-layout") {
            options->input_layout = require_value(arguments, &index);
            if (options->input_layout.empty()) { fail("--input-layout cannot be empty"); }
        }
        else if (arg == "--output-rate") {
            const auto value = require_value(arguments, &index);
            if (value == "input") { options->output_rate = 0; }
            else {
                const auto rate = value == "48k" ? 48000 : to_int(value, "--output-rate");
                if (rate <= 0 || rate > std::numeric_limits<std::uint32_t>::max()) {
                    fail("--output-rate: expected input or a positive sample rate in Hz");
                }
                options->output_rate = static_cast<std::uint32_t>(rate);
            }
        }
        else if (arg == "-o" || arg == "--output") { options->output = require_value(arguments, &index); }
        else if (arg == "--speaker-output") { options->speaker_output = require_value(arguments, &index); }
        else if (arg == "--binaural-output") { options->binaural_output = require_value(arguments, &index); }
        else if (arg == "--speaker-layout") { options->speaker_layout = require_value(arguments, &index); }
        else if (arg == "--damf") { options->damf = true; }
        else if (arg == "--bed-layout") {
            options->bed_layout = require_value(arguments, &index);
            if (options->bed_layout.empty()) { fail("--bed-layout cannot be empty"); }
        }
        else if (arg == "--binaural") { options->binaural = true; }
        else if (arg == "--speaker-format") { options->speaker_format = require_value(arguments, &index); }
        else if (arg == "--binaural-format") { options->binaural_format = require_value(arguments, &index); }
        else if (arg == "--clip-action") { options->clip_action = require_value(arguments, &index); }
        else if (arg == "--speaker-metadata-offset") {
            options->speaker_metadata_offset = static_cast<int>(
                to_int(require_value(arguments, &index), "--speaker-metadata-offset"));
        }
        else if (arg == "--binaural-mode") { options->binaural_mode = require_value(arguments, &index); }
        else if (arg == "--personalized-headphone") {
            options->personalized_headphone_used = true;
            // nargs="?": the path is optional, so the next token may be the input.
            // Without a path the executable-anchored default is resolved later.
            if (static_cast<std::size_t>(index) + 1u < arguments.size() &&
                arguments[static_cast<std::size_t>(index) + 1u][0] != '-') {
                options->personalized_headphone = require_value(arguments, &index);
            }
        }
        else if (arg == "--rosella-filterbank") {
            options->rosella_filterbank = static_cast<int>(
                to_int(require_value(arguments, &index), "--rosella-filterbank"));
            options->rosella_filterbank_set = true;
        }
        else if (arg == "--binaural-tail-seconds") { options->binaural_tail_seconds = to_double(require_value(arguments, &index), "--binaural-tail-seconds"); }
        else if (arg == "--binaural-tail-threshold") { options->binaural_tail_threshold = to_double(require_value(arguments, &index), "--binaural-tail-threshold"); }
        else if (arg == "--binaural-chunk-frames") { options->binaural_chunk_frames = static_cast<int>(to_int(require_value(arguments, &index), "--binaural-chunk-frames")); }
        else if (arg == "--gain-db") { options->gain_db = to_double(require_value(arguments, &index), "--gain-db"); }
        else if (arg == "--duration") { options->duration = to_double(require_value(arguments, &index), "--duration"); options->duration_set = true; }
        else if (arg == "--object-delay-samples") { options->object_delay_samples = static_cast<int>(to_int(require_value(arguments, &index), "--object-delay-samples")); }
        else if (arg == "--trajectory-mode") { options->trajectory_mode = require_value(arguments, &index); }
        else if (arg == "--ffmpeg") { options->ffmpeg = require_value(arguments, &index); }
        else if (arg == "--eac3-drc-scale") { options->eac3_drc_scale = to_double(require_value(arguments, &index), "--eac3-drc-scale"); }
        else if (arg == "--eac3-target-level") { options->eac3_target_level = static_cast<int>(to_int(require_value(arguments, &index), "--eac3-target-level")); }
        else if (arg == "--backend") { options->backend = require_value(arguments, &index); }
        else if (arg == "--native-library") { options->native_library = require_value(arguments, &index); }
        else if (arg == "--native-threads") { options->native_threads = static_cast<int>(to_int(require_value(arguments, &index), "--native-threads")); options->native_threads_set = true; }
        else if (arg == "--metadata-dir") { options->metadata_dir = require_value(arguments, &index); }
        else if (arg == "--metadata-cache") { options->metadata_cache = require_value(arguments, &index); }
        else if (arg == "--metadata-backend") { options->metadata_backend = require_value(arguments, &index); }
        else if (arg == "--print-metadata") { options->print_metadata = require_value(arguments, &index); }
        else if (arg == "--metadata-json") { options->metadata_json = require_value(arguments, &index); }
        else if (arg == "--metadata-only") { options->metadata_only = true; }
        else if (arg == "--keep-raw") { options->keep_raw = true; }
        else if (arg == "--skip-sha256") { options->skip_sha256 = true; }
        else if (arg == "--progress-every") { options->progress_every = static_cast<int>(to_int(require_value(arguments, &index), "--progress-every")); }
        else if (arg == "--bed") { options->bed = require_value(arguments, &index); }
        else if (arg == "--work-dir") { options->work_dir = require_value(arguments, &index); }
        else if (arg == "--report-json") { options->report_json = require_value(arguments, &index); options->report_json_set = true; }
        else if (arg == "--dry-run") { options->dry_run = true; }
        else if (arg == "--quiet") { options->quiet = true; }
        else if (!arg.empty() && arg[0] == '-' && arg != "-") { fail("unrecognized argument: " + arg); }
        else { positional.push_back(arg); }
    }
    if (positional.size() > 1u) {
        fail("unrecognized extra arguments: " + positional[1] +
             (positional.size() > 2u ? " ..." : ""));
    }
    if (positional.empty() || options->help || options->version || options->list_input_layouts) {
        return;
    }
    options->input = positional.front();
    configure_input(options, supplied);
}

// Mirrors the reference resolve_output(): <project>/output plus a mode-specific
// name.  The project directory is the executable's directory, as upstream uses
// the script's directory, so the layout does not depend on the working directory.
std::string resolve_output(const Options& options, const std::string& source,
                           const std::string& executable_directory) {
    const std::string requested = !options.speaker_output.empty() ? options.speaker_output
                                  : !options.binaural_output.empty() ? options.binaural_output
                                                                     : options.output;
    if (!requested.empty()) {
        std::error_code error;
        const fs::path absolute = fs::absolute(fs_utf8::to_path(requested), error);
        return error ? requested : fs_utf8::from_path(absolute);
    }
    const fs::path directory = fs_utf8::to_path(executable_directory) / "output";
    const std::string stem = fs_utf8::from_path(fs_utf8::to_path(source).stem());
    if (!options.speaker_layout.empty()) {
        return fs_utf8::from_path(directory /
                                  fs_utf8::to_path(stem + "." + options.speaker_layout + ".wav"));
    }
    if (options.binaural) {
        return fs_utf8::from_path(directory / fs_utf8::to_path(stem + ".binaural.wav"));
    }
    return fs_utf8::from_path(directory / fs_utf8::to_path(stem + (options.damf ? ".atmos" : ".adm.wav")));
}

// The project directory the reference anchors its defaults at: the directory of
// the running executable, never the working directory.
std::string executable_dir(const std::string& argv0) {
    const std::string own_path = dekophony::cli::executable_path();
    if (!own_path.empty()) {
        const fs::path path = fs_utf8::to_path(own_path);
        if (path.has_parent_path()) {
            return fs_utf8::from_path(path.parent_path());
        }
    }
    if (argv0.empty()) {
        return ".";
    }
    std::error_code error;
    const fs::path path = fs::absolute(fs_utf8::to_path(argv0), error);
    if (error || path.empty()) {
        return ".";
    }
    return fs_utf8::from_path(path.parent_path());
}

std::string resolve_headphone_model(const Options& options, const std::string& project_directory) {
    const std::string path = options.personalized_headphone.empty()
        ? fs_utf8::from_path(fs_utf8::to_path(project_directory) / "HRTF" /
                             "binaural.personalized_headphone")
        : options.personalized_headphone;
    if (!fs_utf8::exists(path)) {
        fail("找不到双耳模型 " + path + "，请用 --personalized-headphone PATH 指定模型文件");
    }
    return path;
}

std::uint32_t binaural_mode_value(const std::string& name) {
    if (name == "off") { return DEKOPHONY_BINAURAL_OFF; }
    if (name == "near") { return DEKOPHONY_BINAURAL_NEAR; }
    if (name == "far") { return DEKOPHONY_BINAURAL_FAR; }
    return DEKOPHONY_BINAURAL_MID;
}

std::uint32_t clip_action_value(const std::string& name) {
    if (name == "continue") { return DEKOPHONY_CLIP_CONTINUE; }
    if (name == "float32") { return DEKOPHONY_CLIP_FLOAT32; }
    if (name == "abort") { return DEKOPHONY_CLIP_ABORT; }
    return DEKOPHONY_CLIP_ASK;
}

std::string format_eta(double seconds) {
    if (seconds < 0.0 || seconds > 86400.0) {
        return "--";
    }
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.0fs", seconds);
    return buffer;
}

struct ReportFile {
    std::string path;
    bool written = false;
};

void DEKOPHONY_CALL write_report(void* user, const char* json, std::size_t size) noexcept {
    auto& report = *static_cast<ReportFile*>(user);
    try {
        std::ofstream file(fs_utf8::to_path(report.path), std::ios::binary);
        file.write(json, static_cast<std::streamsize>(size));
        file.put('\n');
        file.close();
        report.written = file.good();
    } catch (...) {
        // Exceptions cannot cross the C callback. The caller reports the failure.
        report.written = false;
    }
}

void DEKOPHONY_CALL on_event(void* user, const dekophony_event* event) {
    const Options* options = static_cast<const Options*>(user);
    if (event == nullptr) {
        return;
    }
    switch (event->type) {
        case DEKOPHONY_EV_PROGRESS: {
            if (options->quiet) {
                return;
            }
            const double fraction = event->progress >= 0.0 ? event->progress : 0.0;
            const double remaining =
                fraction > 0.0 ? event->elapsed_seconds * (1.0 - fraction) / fraction : -1.0;
            std::printf("[%s] %llu/%llu  %.1fx realtime  ETA %s\n", event->stage_name,
                        static_cast<unsigned long long>(event->current_frame),
                        static_cast<unsigned long long>(event->total_frames),
                        event->realtime_factor, format_eta(remaining).c_str());
            std::fflush(stdout);
            return;
        }
        case DEKOPHONY_EV_LOG: {
            if (options->quiet || event->log_level < DEKOPHONY_LOG_INFO || event->message[0] == '\0') {
                return;
            }
            std::printf("[%s] %s\n", event->stage_name, event->message);
            std::fflush(stdout);
            return;
        }
        case DEKOPHONY_EV_WARNING:
            std::printf("[warning] %s\n", event->message);
            return;
        case DEKOPHONY_EV_ERROR:
            std::fprintf(stderr, "[error] %s (%s)\n", event->message,
                         dekophony_error_name(event->error_code));
            return;
        default:
            if (options->quiet || event->log_level < DEKOPHONY_LOG_INFO || event->message[0] == '\0') {
                return;
            }
            std::printf("[%s] %s\n", event->stage_name, event->message);
            return;
    }
}

}  // namespace

int main(int argc, char** argv) {
    dekophony::cli::configure_console();
    const std::vector<std::string> arguments = dekophony::cli::command_line_arguments(argc, argv);
    Options options;
    try {
        parse_args(arguments, &options);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "dekophony: error: %s\n", error.what());
        return 2;
    }
    if (options.version) {
        std::printf("dekophony %s (dekophony_core ABI %u)\n", dekophony_version_string(),
                    static_cast<unsigned>(dekophony_abi_version()));
        return 0;
    }
    if (options.help) {
        print_usage();
        return 0;
    }
    if (options.list_input_layouts) {
        dekophony::cli::list_input_layouts();
        return 0;
    }
    if (options.input.empty()) {
        print_usage();
        return 2;
    }

    try {
        check_choice(options.speaker_format, "--speaker-format", {"float32", "int24"});
        check_choice(options.binaural_format, "--binaural-format", {"float32", "int24"});
        check_choice(options.clip_action, "--clip-action",
                     {"ask", "continue", "float32", "abort"});
        check_choice(options.binaural_mode, "--binaural-mode", {"off", "near", "mid", "far"});
        check_choice(options.trajectory_mode, "--trajectory-mode", {"compact", "dense64"});
        check_choice(options.backend, "--backend", {"auto", "native", "python"});
        check_choice(options.print_metadata, "--print-metadata", {"none", "summary", "frames"});
        check_choice(options.metadata_backend, "--metadata-backend", {"auto", "emdf", "sidecar"});
        if (options.rosella_filterbank != 1 && options.rosella_filterbank != 2) {
            fail("--rosella-filterbank: invalid choice: " +
                 std::to_string(options.rosella_filterbank) + " (choose from 1, 2)");
        }

        const bool speaker_mode = !options.speaker_layout.empty();
        const bool binaural_mode = options.binaural;
        if (options.damf && (speaker_mode || binaural_mode)) {
            fail("--damf 与 --speaker-layout 或 --binaural 不能同时使用");
        }
        if (speaker_mode && binaural_mode) {
            fail("argument --binaural: not allowed with argument --speaker-layout");
        }
        if (options.binaural_mode == "off" && (speaker_mode || binaural_mode)) {
            fail("--binaural-mode off 仅用于 ADM BWF 和 DAMF 输出，"
                 "直接双耳渲染请使用 near/mid/far");
        }
        if (!options.speaker_output.empty() && !speaker_mode) {
            fail("--speaker-output 必须与 --speaker-layout 一起使用");
        }
        if (!options.binaural_output.empty() && !binaural_mode) {
            fail("--binaural-output 必须与 --binaural 一起使用");
        }
        const bool specific_output =
            !options.speaker_output.empty() || !options.binaural_output.empty();
        if (!options.output.empty() && specific_output) {
            fail("-o/--output 与 --speaker-output/--binaural-output 不能同时使用");
        }
        if (!options.speaker_output.empty() && !options.binaural_output.empty()) {
            fail("--speaker-output 与 --binaural-output 不能同时使用");
        }
        if (options.speaker_metadata_offset < 0) {
            fail("speaker-metadata-offset 不能为负数");
        }
        if (options.personalized_headphone_used && !binaural_mode) {
            fail("--personalized-headphone 仅与 --binaural 一起使用");
        }
        if (options.rosella_filterbank_set && !binaural_mode) {
            fail("--rosella-filterbank 仅与 --binaural 一起使用");
        }
        if (!std::isfinite(options.binaural_tail_seconds) ||
            options.binaural_tail_seconds < 0.0) {
            fail("binaural-tail-seconds 必须是非负有限值");
        }
        if (!std::isfinite(options.binaural_tail_threshold) ||
            options.binaural_tail_threshold < 0.0) {
            fail("binaural-tail-threshold 必须是非负有限值");
        }
        if (options.binaural_chunk_frames <= 0) {
            fail("binaural-chunk-frames 必须大于 0");
        }
        if (options.duration_set &&
            (!std::isfinite(options.duration) || options.duration <= 0.0 ||
             options.duration * kRate / kFrameSamples >=
                 static_cast<double>(std::numeric_limits<std::uint64_t>::max()))) {
            fail("duration 必须为可表示的正数");
        }
        if (options.object_delay_samples < 0) {
            fail("object-delay-samples 不能为负数");
        }
        if (options.native_threads_set && options.native_threads < 1) {
            fail("native-threads 必须大于 0");
        }
        if (!std::isfinite(options.gain_db) || std::abs(options.gain_db) > 200.0) {
            fail("gain-db 超出支持范围");
        }
        // Options this build cannot honour: fail loudly instead of ignoring them.
        if (options.backend == "python") {
            fail("--backend python 不可用，请使用 auto 或 native");
        }
        if (options.metadata_backend == "sidecar" || !options.metadata_dir.empty() ||
            !options.metadata_cache.empty()) {
            fail("metadata sidecar 在本构建中不可用（始终直接扫描 EMDF）");
        }
        if (!options.native_library.empty()) {
            std::fprintf(stderr, "[info] --native-library 在本构建中忽略（单一 dekophony_core.dll）\n");
        }
        if (!fs_utf8::exists(options.input)) {
            fail("输入文件不存在: " + options.input);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "dekophony: error: %s\n", error.what());
        return 2;
    }

    const bool speaker_mode = !options.speaker_layout.empty();
    const bool binaural_mode = options.binaural;
    const std::string project_directory =
        executable_dir(arguments.empty() ? std::string() : arguments.front());
    std::string output_path = resolve_output(options, options.input, project_directory);
    if (options.damf) {
        std::vector<char> manifest(output_path.size() + sizeof(".atmos"));
        if (dekophony_frontend_damf_path(output_path.c_str(), options.report_json.c_str(),
                                         manifest.data(), manifest.size()) != DEKOPHONY_OK) {
            std::fprintf(stderr, "dekophony: %s\n", dekophony_last_error_detail());
            return 2;
        }
        output_path = manifest.data();
    }
    dekophony_task_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    config.input_path = options.input.c_str();
    config.output_path = output_path.c_str();
    config.ffmpeg_path = options.ffmpeg.empty() ? nullptr : options.ffmpeg.c_str();
    config.bed_path = options.bed.empty() ? nullptr : options.bed.c_str();
    config.work_dir = options.work_dir.empty() ? nullptr : options.work_dir.c_str();
    config.eac3_drc_scale = options.eac3_drc_scale;
    config.eac3_target_level = options.eac3_target_level;
    config.operation =
        binaural_mode ? DEKOPHONY_OP_BINAURAL : speaker_mode ? DEKOPHONY_OP_SPEAKER
        : options.damf ? DEKOPHONY_OP_DAMF : DEKOPHONY_OP_ADM_BWF;
    config.bed_layout = options.bed_layout.empty() ? nullptr : options.bed_layout.c_str();
    const std::string& requested_format =
        binaural_mode ? options.binaural_format : options.speaker_format;
    config.output_format =
        requested_format == "int24" ? DEKOPHONY_FORMAT_PCM24 : DEKOPHONY_FORMAT_FLOAT32;
    config.clip_action = clip_action_value(options.clip_action);
    config.speaker_layout_name = speaker_mode ? options.speaker_layout.c_str() : nullptr;
    config.speaker_metadata_offset = static_cast<std::uint32_t>(options.speaker_metadata_offset);
    config.binaural_mode = binaural_mode_value(options.binaural_mode);
    config.adm_binaural_mode = binaural_mode_value(options.binaural_mode);
    config.rosella_filterbank = static_cast<std::uint32_t>(options.rosella_filterbank);
    config.binaural_tail_seconds = options.binaural_tail_seconds;
    config.binaural_tail_threshold = options.binaural_tail_threshold;
    config.binaural_chunk_frames = static_cast<std::uint32_t>(options.binaural_chunk_frames);
    config.object_delay_samples = static_cast<std::uint32_t>(options.object_delay_samples);
    config.trajectory_mode =
        options.trajectory_mode == "dense64" ? DEKOPHONY_TRAJECTORY_DENSE64 : DEKOPHONY_TRAJECTORY_COMPACT;
    config.gain_db = options.gain_db;
    config.progress_interval_frames = static_cast<std::uint32_t>(options.progress_every);
    config.native_threads =
        options.native_threads_set ? static_cast<std::uint32_t>(options.native_threads) : 0u;
    config.print_metadata = options.print_metadata == "frames"     ? 2u
                            : options.print_metadata == "summary"  ? 1u
                                                                   : 0u;
    config.metadata_json_path =
        options.metadata_json.empty() ? nullptr : options.metadata_json.c_str();
    config.duration_frames =
        options.duration_set
            ? static_cast<std::uint64_t>(
                  std::ceil(options.duration * kRate / static_cast<double>(kFrameSamples)))
            : 0u;
    config.flags = 0u;
    if (options.skip_sha256) { config.flags |= DEKOPHONY_TASK_F_SKIP_SHA256; }
    if (options.keep_raw) { config.flags |= DEKOPHONY_TASK_F_KEEP_INTERMEDIATE; }
    if (options.metadata_only) { config.flags |= DEKOPHONY_TASK_F_METADATA_ONLY; }
    if (options.quiet) { config.flags |= DEKOPHONY_TASK_F_QUIET; }

    std::string personalized_path;
    if (binaural_mode) {
        try {
            personalized_path = resolve_headphone_model(options, project_directory);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "dekophony: error: %s\n", error.what());
            return 2;
        }
        config.personalized_headphone_path = personalized_path.c_str();
    }

    if (options.wav) {
        try {
            return dekophony::cli::render_wav(config, options.input_layout, options.output_rate,
                                              options.dry_run);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "dekophony: error: %s\n", error.what());
            return 1;
        }
    }

    std::error_code directory_error;
    fs::create_directories(fs_utf8::to_path(output_path).parent_path(), directory_error);

    // bed_path selects predecoded PCM. With it unset the DLL opens the
    // configured FFmpeg backend. Neither decoder's C++ state leaves the DLL.
    dekophony_validation_issue issues[32]{};
    std::uint32_t issue_count = 0;
    const auto validated = dekophony_task_validate(&config, issues, 32u, &issue_count);
    for (std::uint32_t index = 0; index < std::min(issue_count, 32u); ++index) {
        if (issues[index].severity >= 2u) {
            std::fprintf(stderr, "[error] %s: %s\n", issues[index].field, issues[index].message);
        } else if (!options.quiet) {
            std::fprintf(stderr, "[warning] %s: %s\n", issues[index].field,
                         issues[index].message);
        }
    }
    if (validated != DEKOPHONY_OK) {
        std::fprintf(stderr, "dekophony: error: configuration rejected (%u issue(s))\n", issue_count);
        return 2;
    }
    if (options.dry_run) {
        std::printf("configuration accepted (%u issue(s))\n", issue_count);
        return 0;
    }

    dekophony_event_sink sink{};
    sink.struct_size = sizeof(sink);
    sink.callback = &on_event;
    sink.user = &options;

    if (!options.quiet) {
        const char* mode_name = binaural_mode ? "binaural" : speaker_mode ? "speaker" :
                                options.damf ? "damf" : "adm";
        std::printf("[cli] %s -> %s (%s)\n", options.input.c_str(), output_path.c_str(),
                    mode_name);
        std::fflush(stdout);
    }

    dekophony_task_result result{};
    ReportFile report{options.report_json_set ? options.report_json : (output_path + ".report.json")};
    const auto status = dekophony_task_execute_with_report(&config, &sink, &result, write_report, &report);
    if (!report.written) {
        std::fprintf(stderr, "[warning] cannot write report: %s\n", report.path.c_str());
    }

    std::printf("\nresult: %s\n", status == DEKOPHONY_OK ? "ok" : dekophony_error_name(status));
    std::printf("  output        : %s\n", output_path.c_str());
    if (options.damf && status == DEKOPHONY_OK) {
        std::printf("  audio         : %s.audio\n  metadata      : %s.metadata\n",
                    output_path.c_str(), output_path.c_str());
    }
    std::printf("  frames        : %llu (%.2f s)\n",
                static_cast<unsigned long long>(result.input_frames), result.duration_sec);
    std::printf("  output samples: %llu\n",
                static_cast<unsigned long long>(result.output_samples));
    std::printf(options.damf ? "  manifest bytes: %llu\n" : "  output bytes  : %llu\n",
                static_cast<unsigned long long>(result.output_file_bytes));
    std::printf("  format        : %s\n",
                result.output_format_actual == DEKOPHONY_FORMAT_PCM24 ? "int24" : "float32");
    std::printf("  peak          : %.9g (%llu sample frame(s) above full scale)\n", result.output_peak,
                static_cast<unsigned long long>(result.output_over_unity_values));
    std::printf(options.damf ? "  manifest SHA  : %s\n" : "  sha256        : %s\n",
                result.output_sha256[0] != '\0' ? result.output_sha256 : "(skipped)");
    if (report.written) { std::printf("  report        : %s\n", report.path.c_str()); }
    // Each stage time is measured where that stage actually runs, and the three
    // stages now overlap (see the pipeline in core/task/task.cpp), so the stage
    // times deliberately do not add up to the wall-clock total.
    std::printf("  timings       : decode %.2fs, joc %.2fs, dsp %.2fs, write %.2fs"
                " (stage times, concurrent), total %.2fs\n",
                result.t_decode_bed, result.t_render, result.t_render_dsp, result.t_write_file,
                result.t_total);
    if (status != DEKOPHONY_OK) {
        std::fprintf(stderr, "dekophony: error: %s: %s\n", result.error_stage, result.error_message);
    }
    return status == DEKOPHONY_OK ? 0 : 1;
}
