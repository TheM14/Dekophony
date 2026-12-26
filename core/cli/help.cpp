#include "options.h"

#include <cstdio>
#include <string>

#include "dekophony_version.h"
#include "platform.h"

namespace dekophony::cli {
namespace {

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.8g", value);
    return text;
}

}  // namespace

void print_usage(HelpLanguage language) {
    const bool zh = language == HelpLanguage::Chinese ||
                    (language == HelpLanguage::Automatic && prefers_chinese_help());
    const Options defaults;
    const auto section = [zh](const char* chinese, const char* english) {
        std::printf("\n%s\n", zh ? chinese : english);
    };
    const auto option = [zh](const char* syntax, const char* chinese, const char* english,
                             const std::string& value = {}) {
        std::printf("  %-31s  %s", syntax, zh ? chinese : english);
        if (!value.empty()) {
            std::printf(zh ? "（默认 %s）" : " (default %s)", value.c_str());
        }
        std::putchar('\n');
    };
    const auto detail = [](const char* text) { std::printf("  %31s  %s\n", "", text); };

    std::puts(zh ? "用法  dekophony [选项] input" : "Usage: dekophony [options] input");
    std::puts(zh ? DEKOPHONY_PRODUCT_NAME " 支持母版导出、扬声器渲染和双耳渲染。"
                 : DEKOPHONY_PRODUCT_NAME " exports masters and renders speaker or binaural WAVs.");
    option("input", "E-AC-3 JOC（裸流、EB3、MP4/M4A、Matroska、TS/M2TS）或多声道 WAV",
           "E-AC-3 JOC (raw, EB3, MP4/M4A, Matroska, TS/M2TS) or multichannel WAV");
    option("-h, --help", "按系统语言显示帮助", "Show help in the system language");
    option("--help=zh, --help=en", "指定中文或英文帮助", "Show help in Chinese or English");
    option("--version", "显示版本并退出", "Print the version and exit");

    section("标准输入（用 - 代替文件名）", "Standard input (use - as the input path)");
    option("--input-format F", "自动识别裸 E-AC-3 或 WAV，或手动指定格式",
           "Detect raw E-AC-3 or WAV, or specify a format", defaults.input_format);
    detail("auto | eac3 | wav | f32le");
    option("", "E-AC-3 暂存于工作目录，收完后再处理。", "E-AC-3 is staged in the work directory for replay.");
    option("", "WAV 和交错 f32le 边读边渲染，输入输出均为 48 kHz。",
           "Stream WAV or interleaved f32le at 48 kHz in and out.");
    option("", "无头 f32le 必须指定 --input-layout。", "Raw f32le requires --input-layout.");

    section("多声道 WAV 输入（默认双耳渲染）", "Multichannel WAV input (binaural by default)");
    option("--input-layout L", "输入布局，auto 按声道数推断",
           "Input layout, auto uses the channel count", defaults.input_layout);
    detail("auto | 2.0 | 5.1 | 7.1");
    option("--list-input-layouts", "列出输入布局并退出", "List input layouts and exit");
    option("--output-rate R", "输出采样率，单位 Hz", "Output sample rate in Hz",
           std::to_string(defaults.output_rate));
    option("", "用 input 保留输入采样率。内部渲染固定为 48 kHz。",
           "Use input to keep the source rate. Rendering runs at 48 kHz.");

    section("输出模式（JOC 默认导出 ADM BWF）", "Output mode (ADM BWF by default for JOC)");
    option("--damf", "导出 DAMF 的三个文件", "Export the three DAMF files");
    detail(".atmos, .atmos.audio, .atmos.metadata");
    option("--bed-layout L", "母版声床布局，0.1 仅含 LFE", "Master bed layout, with LFE only in 0.1");
    option("", "ADM BWF 可选 5.1、7.1、7.1.2", "ADM BWF supports 5.1, 7.1, 7.1.2", "5.1");
    option("", "DAMF 可选 0.1、5.1、7.1、7.1.2", "DAMF supports 0.1, 5.1, 7.1, 7.1.2", "0.1");
    option("", "两种母版均为 48 kHz、24 位 PCM。采样峰值超过 1 时，",
           "Both masters use 48 kHz, 24-bit PCM. If the sample peak");
    option("", "所有轨道一起衰减，使峰值降至 -0.1 dBFS。",
           "exceeds 1, all tracks are attenuated together to -0.1 dBFS.");
    option("--speaker-layout L", "按指定扬声器布局渲染 WAV", "Render WAV for this speaker layout");
    detail("2.0 3.1 4.0 5.1 7.1 5.1.2 5.1.4 7.1.2 7.1.4 9.1.4 9.1.6 6.0");
    option("--binaural", "用 Rosella Binaural Renderer 渲染双耳 WAV",
           "Render a binaural WAV with Rosella Binaural Renderer");

    section("输出文件", "Output files");
    option("-o, --output PATH", "指定路径。默认写入程序目录下的 output/，文件名为",
           "Output path. Defaults to output/ next to the executable.");
    detail("<name>.adm.wav, <name>.atmos, <name>.<layout>.wav,");
    detail("<name>.binaural.wav");
    option("--speaker-output PATH", "扬声器 WAV 路径，需指定 --speaker-layout",
           "Speaker WAV path, requires --speaker-layout");
    option("--binaural-output PATH", "双耳 WAV 路径，仅用于双耳渲染",
           "Binaural WAV path, for binaural rendering only");
    option("--speaker-format F", "扬声器 WAV 格式 float32|int24",
           "Speaker WAV format float32|int24", defaults.speaker_format);
    option("--binaural-format F", "双耳 WAV 格式 float32|int24",
           "Binaural WAV format float32|int24", defaults.binaural_format);
    option("--clip-action A", "直接渲染 int24 WAV 时的削波处理",
           "Clipping policy for rendered int24 WAVs", defaults.clip_action);
    detail("ask | continue | float32 | abort");

    section("渲染与对象元数据", "Rendering and object metadata");
    option("--speaker-metadata-offset N", "元数据相对帧起点的偏移，单位为采样点",
           "Offset from frame start in samples",
           "JOC " + std::to_string(defaults.speaker_metadata_offset) + " / WAV 0");
    option("--binaural-mode M", "双耳模式 off|near|mid|far", "Binaural mode off|near|mid|far",
           defaults.binaural_mode);
    option("", "仅导出母版时可选 off。", "Only master exports allow off.");
    option("", "对象和声床共用此模式，LFE 固定为 off。",
           "Objects and beds share the mode except LFE (always off).");
    option("", "DAMF 将 mid 写为 undefined，由接收端采用默认模式。",
           "DAMF writes mid as undefined to use the receiver default.");
    option("--personalized-headphone [PATH]", "Rosella 个性化模型，默认位于程序目录下",
           "Rosella model, default path relative to the executable");
    detail("HRTF/binaural.personalized_headphone");
    option("--rosella-filterbank N", "Rosella 滤波器组", "Rosella filter bank",
           std::to_string(defaults.rosella_filterbank));
    detail("1 = 13 taps / 6 slots, 2 = 11 taps / 3 slots");
    option("--binaural-tail-seconds S", "双耳尾声上限，单位为秒", "Binaural tail limit in seconds",
           "JOC " + number(defaults.binaural_tail_seconds) + " / WAV " + number(kWavTailSeconds));
    option("--binaural-tail-threshold T", "JOC 双耳尾声裁切阈值", "JOC binaural tail cutoff",
           number(defaults.binaural_tail_threshold));
    option("--binaural-chunk-frames N", "兼容参数，当前每批固定 98304 个采样点",
           "Compatibility option. Batches are fixed at 98304 samples.");
    option("--gain-db X", "统一增益（dB），在母版峰值检测前应用",
           "Gain in dB, applied before master peak detection", number(defaults.gain_db));
    option("--duration S", "仅处理开头 S 秒，向上取整到整帧",
           "Process the first S seconds, rounded up to whole frames");
    option("--object-delay-samples N", "对象 PCM 与 OAMD 时间补偿，单位为采样点",
           "PCM/OAMD alignment in samples",
           "JOC " + std::to_string(defaults.object_delay_samples) + " / WAV 0");
    option("--trajectory-mode M", "ADM 对象轨迹表示 compact|dense64",
           "ADM object trajectories compact|dense64", defaults.trajectory_mode);

    section("JOC 输入与解码", "JOC input and decoding");
    option("--audio-track ID", "指定 MP4 轨道 ID、Matroska 轨号或 TS PID（十进制）",
           "MP4 track ID, Matroska track number or TS PID (decimal)");
    option("--program N", "指定 MPEG-TS 节目号", "Select an MPEG-TS program number");
    option("--audio-language TAG", "优先选择匹配语言标签的 E-AC-3 音轨",
           "Prefer an E-AC-3 track with this language tag");
    option("--init-segment PATH", "为分片 MP4 媒体段提供初始化文件",
           "Initialization file for a fragmented MP4 media segment");
    option("--bed PATH", "用已解码的 6 或 8 声道 float32 PCM 跳过原生解码",
           "Use decoded 6- or 8-channel float32 PCM to bypass native decoding");
    option("--eac3-drc-scale X", "动态范围压缩比例 0 至 1，0 关闭 dynrng",
           "DRC scale from 0 to 1, 0 disables dynrng", number(defaults.eac3_drc_scale));
    option("--eac3-target-level N", "对白目标电平 -31 至 -1 dBFS，0 关闭",
           "Dialogue target -31 to -1 dBFS, 0 disables adjustment", std::to_string(defaults.eac3_target_level));
    option("--backend B", "JOC 与扬声器 DSP 后端 auto|native",
           "JOC and speaker DSP backend auto|native", defaults.backend);
    option("--native-threads N", "JOC 总线程数，含调用线程，超过 15 按 15 处理",
           "JOC threads including the caller, capped at 15", "1");

    section("诊断与运行选项", "Diagnostics and execution");
    option("--print-metadata M", "元数据输出 none|summary|frames",
           "Metadata output none|summary|frames", defaults.print_metadata);
    option("--metadata-json PATH", "将元数据摘要写入 JSON", "Write a JSON metadata summary");
    option("--metadata-only", "解析和输出元数据后退出", "Exit after metadata inspection");
    option("--keep-raw", "保留母版衰减前的 16 声道 f32le 对象文件",
           "Keep the 16-channel f32le object file before attenuation");
    option("--skip-sha256", "跳过输出文件的 SHA-256 复扫", "Skip the final SHA-256 file scan");
    option("--progress-every N", "渲染和收尾写盘时每 N 帧更新进度",
           "Report every N frames during render and write",
           std::to_string(defaults.progress_every));
    option("--work-dir DIR", "临时目录", "Temporary directory");
    option("--report-json PATH", "JOC 任务报告路径", "JOC task report path", "<output>.report.json");
    option("--dry-run", "仅校验配置", "Validate the configuration and exit");
    option("--quiet", "仅显示警告和错误", "Only show warnings and errors");
}

}  // namespace dekophony::cli
