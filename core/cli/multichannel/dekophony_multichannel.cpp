// WAV I/O and rate conversion around the same PCM stream used by embedders.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "pcm_resampler.h"
#include "wav_pcm.h"
#include "dekophony/multichannel_pcm.h"
#include "stream/stream.h"

namespace {

constexpr auto kTargetRate = dekophony::audio::kSampleRate;

void usage() {
    std::printf(
        "usage: dekophony_multichannel INPUT.wav -o OUTPUT.wav [options]\n"
        "  --layout auto|2.0|5.1|7.1   WAV channel layout (auto by channel count)\n"
        "  --model PATH                 Rosella .personalized_headphone model\n"
        "  --mode near|mid|far          Rosella binaural profile (default mid)\n"
        "  --filterbank 1|2             Rosella filterbank (default 1)\n"
        "  --tail-seconds SECONDS       room tail (default 2.0)\n"
        "  --output-rate 48000|input|N  output rate (default 48000; non-48k adds\n"
        "                               a second resampling pass)\n"
        "  --list-layouts\n"
        "\n"
        "Prefer a 48 kHz float32 WAV; let ffmpeg/libsoxr do the one conversion:\n"
        "  ffmpeg -i INPUT -af \"aresample=resampler=soxr:precision=28:osr=48000\" "
        "-c:a pcm_f32le OUT.wav\n"
        "44.1/88.2/176.4 or 48/96/192 kHz accepted; non-48k is converted once in.\n");
}

std::string model_default() {
    return "HRTF/binaural.personalized_headphone";
}

}  // namespace

int main(int argc, char** argv) {
    std::string input;
    std::string output;
    std::string layout_name = "auto";
    std::string model_path = model_default();
    std::string mode = "mid";
    int filterbank = 1;
    double tail_seconds = 2.0;
    std::string output_rate = "48000";

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto next = [&](const char* option) -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", option);
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--layout") {
            layout_name = next("--layout");
        } else if (arg == "--model") {
            model_path = next("--model");
        } else if (arg == "--mode") {
            mode = next("--mode");
        } else if (arg == "--filterbank") {
            filterbank = std::stoi(next("--filterbank"));
        } else if (arg == "--tail-seconds") {
            tail_seconds = std::stod(next("--tail-seconds"));
        } else if (arg == "--output-rate") {
            output_rate = next("--output-rate");
        } else if (arg == "--list-layouts") {
            for (const auto& layout : dekophony::multichannel::layouts()) {
                std::printf("%.*s: %zu channels\n", static_cast<int>(layout.name.size()),
                            layout.name.data(), layout.channels.size());
            }
            return 0;
        } else if (arg == "-o" || arg == "--output") {
            output = next("-o");
        } else if (arg == "-h" || arg == "--help") {
            usage();
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return 2;
        } else if (input.empty()) {
            input = arg;
        } else {
            std::fprintf(stderr, "unexpected argument: %s\n", arg.c_str());
            return 2;
        }
    }
    if (input.empty()) {
        usage();
        return 2;
    }
    if (output.empty()) {
        output = input + ".binaural.wav";
    }

    dekophony::io::WavAudio wav;
    dekophony::Status status = dekophony::io::read_wav_file(input, &wav);
    if (!status.ok()) {
        std::fprintf(stderr, "read: %s\n", status.message().c_str());
        return 1;
    }
    const auto* layout = dekophony::multichannel::find_layout(layout_name, wav.channels);
    if (!layout) {
        std::fprintf(stderr, "unsupported layout: %s (%u channels)\n", layout_name.c_str(),
                     static_cast<unsigned>(wav.channels));
        return 2;
    }

    std::vector<float> pcm48;
    if (wav.sample_rate == kTargetRate) {
        pcm48 = std::move(wav.samples);
    } else {
        std::fprintf(
            stderr,
            "warning: input is %u Hz and was converted once to 48000 Hz; prefer "
            "ffmpeg/libsoxr to produce 48 kHz float32 first:\n"
            "  ffmpeg -i INPUT -af \"aresample=resampler=soxr:precision=28:osr=48000\" "
            "-c:a pcm_f32le OUT.wav\n",
            static_cast<unsigned>(wav.sample_rate));
        status = dekophony::io::resample_interleaved(
            wav.samples.data(), wav.samples.size() / wav.channels, wav.channels,
            wav.sample_rate, kTargetRate, &pcm48);
        if (!status.ok()) {
            std::fprintf(stderr, "resample: %s\n", status.message().c_str());
            return 1;
        }
    }
    const std::size_t frames = pcm48.size() / wav.channels;

    dekophony::stream::Config config;
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.output = DEKOPHONY_STREAM_OUT_BINAURAL;
    config.pcm_layout = layout->name;
    config.personalized_headphone_path = model_path;
    config.binaural_mode = (mode == "near") ? DEKOPHONY_BINAURAL_NEAR
                         : (mode == "far") ? DEKOPHONY_BINAURAL_FAR : DEKOPHONY_BINAURAL_MID;
    config.rosella_filterbank = filterbank == 2 ? DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED
                                              : DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC;
    config.tail_seconds = tail_seconds;
    config.object_delay_samples = 0;
    dekophony::stream::Stream stream;
    status = stream.create(config);
    if (status.ok()) {
        status = stream.push_pcm_layout(pcm48.data(), frames, wav.channels, nullptr);
    }
    if (status.ok()) { status = stream.flush(); }
    if (!status.ok()) {
        std::fprintf(stderr, "render: %s\n", status.message().c_str());
        return 1;
    }
    std::vector<float> stereo(stream.buffered_samples() * 2);
    if (!stereo.empty()) {
        std::size_t produced = 0;
        status = stream.pull(stereo.data(), stereo.size() / 2, &produced);
        if (!status.ok()) {
            std::fprintf(stderr, "output: %s\n", status.message().c_str());
            return 1;
        }
        stereo.resize(produced * 2);
    }
    std::uint32_t target_rate = wav.sample_rate;
    if (output_rate == "48k" || output_rate == "48000") {
        target_rate = kTargetRate;
    } else if (output_rate != "input") {
        target_rate = static_cast<std::uint32_t>(std::stoul(output_rate));
    }
    if (target_rate != kTargetRate) {
        std::fprintf(stderr,
                     "warning: non-48k output adds a second resampling pass; the "
                     "native binaural output rate is 48000 Hz\n");
        std::vector<float> converted;
        status = dekophony::io::resample_interleaved(
            stereo.data(), stereo.size() / 2, 2, kTargetRate, target_rate, &converted);
        if (!status.ok()) {
            std::fprintf(stderr, "output resample: %s\n", status.message().c_str());
            return 1;
        }
        stereo.swap(converted);
    }
    status = dekophony::io::write_wav_float32(output, target_rate, 2, stereo.data(),
                                        stereo.size() / 2);
    if (!status.ok()) {
        std::fprintf(stderr, "write: %s\n", status.message().c_str());
        return 1;
    }
    std::printf("input: %s (%u ch, %u Hz, %zu frames)\n", input.c_str(),
                static_cast<unsigned>(wav.channels), static_cast<unsigned>(wav.sample_rate),
                frames);
    std::printf("layout: %s\n", config.pcm_layout.c_str());
    std::printf("output: %s (%u Hz, %zu frames)\n", output.c_str(),
                static_cast<unsigned>(target_rate), stereo.size() / 2);
    return 0;
}
