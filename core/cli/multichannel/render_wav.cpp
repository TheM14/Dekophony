#include "render_wav.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <vector>

#include "dekophony/multichannel_pcm.h"
#include "foundation/fs_utf8.h"
#include "pcm_resampler.h"
#include "stream/stream.h"
#include "task/wav_writer.h"
#include "wav_pcm.h"

namespace dekophony::cli {
namespace {

constexpr auto kRate = audio::kSampleRate;

int error(const std::string& message, int code = 2) {
    std::fprintf(stderr, "dekophony: error: %s\n", message.c_str());
    return code;
}

Status convert_rate(std::vector<float>& pcm, std::uint32_t channels, std::uint32_t from,
                    std::uint32_t to) {
    if (from == to) { return Status::success(); }
    std::fprintf(stderr, "[warning] resampling WAV from %u to %u Hz\n", from, to);
    std::vector<float> converted;
    auto status = io::resample_interleaved(pcm.data(), pcm.size() / channels,
                                           static_cast<int>(channels), from, to, &converted);
    if (!status.ok()) { return status; }
    if (converted.empty()) {
        return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "wav", "no samples after resampling");
    }
    pcm.swap(converted);
    return Status::success();
}

// Pull between pushes so that the stream's PCM queue stays bounded. The
// final pull includes any partial input block and Rosella's delayed output.
Status render(stream::Stream& stream, const io::WavAudio& wav, std::size_t samples,
              std::vector<float>& output) {
    const auto channels = stream.info().output_channels;
    constexpr std::size_t kBatch = 8 * audio::kFrameSamples;
    for (std::size_t start = 0; start < samples; start += kBatch) {
        const auto count = std::min(kBatch, samples - start);
        auto status = stream.push_pcm_layout(wav.samples.data() + start * wav.channels,
                                             count, wav.channels, nullptr);
        if (!status.ok()) { return status; }
        if (start + count == samples) {
            status = stream.flush();
            if (!status.ok()) { return status; }
        }
        const auto ready = stream.buffered_samples();
        if (!ready) { continue; }
        const auto offset = output.size();
        output.resize(offset + ready * channels);
        std::size_t produced = 0;
        status = stream.pull(output.data() + offset, ready, &produced);
        if (!status.ok()) { return status; }
        output.resize(offset + produced * channels);
    }
    return Status::success();
}

Status write_output(const dekophony_task_config& settings, const std::vector<float>& pcm,
                    std::uint32_t channels, std::uint32_t rate, std::uint32_t& format) {
    double peak = 0;
    std::uint64_t over = 0;
    if (settings.output_format == DEKOPHONY_FORMAT_PCM24) {
        for (std::size_t i = 0; i < pcm.size(); i += channels) {
            double frame_peak = 0;
            for (std::size_t c = 0; c < channels; ++c) {
                frame_peak = std::max(frame_peak, std::abs(static_cast<double>(pcm[i + c])));
            }
            peak = std::max(peak, frame_peak);
            if (frame_peak > 1.0) { ++over; }
        }
    }
    auto status = io::select_wav_format(settings.output_format, settings.clip_action, peak, over,
                                        &format);
    if (!status.ok()) { return status; }

    io::WavWriter writer;
    const auto type = format == DEKOPHONY_FORMAT_PCM24 ? io::SampleFormat::Int24
                                                       : io::SampleFormat::Float32;
    const std::size_t samples = pcm.size() / channels;
    status = writer.open(settings.output_path, channels, rate, type, samples);
    if (!status.ok()) { return status; }
    constexpr std::size_t kBlock = 4096;
    for (std::size_t i = 0; i < samples; i += kBlock) {
        status = writer.write(pcm.data() + i * channels, std::min(kBlock, samples - i));
        if (!status.ok()) { return status; }
    }
    return writer.finalize();
}

}  // namespace

void list_input_layouts() {
    for (const auto& layout : multichannel::layouts()) {
        std::printf("%.*s: %zu channels\n", static_cast<int>(layout.name.size()),
                    layout.name.data(), layout.channels.size());
    }
}

int render_wav(const dekophony_task_config& settings, const std::string& input_layout,
               std::uint32_t output_rate, bool dry_run) {
    namespace fs = std::filesystem;
    const auto output = fs_utf8::to_path(settings.output_path);
    std::error_code ec;
    if (fs::equivalent(output, fs_utf8::to_path(settings.input_path), ec) ||
        (settings.personalized_headphone_path &&
         fs::equivalent(output, fs_utf8::to_path(settings.personalized_headphone_path), ec))) {
        return error("WAV output would overwrite an input file");
    }
    if (fs::is_directory(output, ec)) { return error("WAV output is a directory"); }

    io::WavAudio wav;
    auto status = io::read_wav_file(settings.input_path, &wav);
    if (!status.ok()) { return error(status.message()); }
    const auto* layout = multichannel::find_layout(input_layout, wav.channels);
    if (!layout) {
        return error("unsupported --input-layout " + input_layout + " for a " +
                     std::to_string(wav.channels) + "-channel WAV (expected 2.0, 5.1 or 7.1)");
    }
    const bool binaural = settings.operation == DEKOPHONY_OP_BINAURAL;
    stream::Config config;
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.pcm_layout = layout->name;
    config.gain_db = settings.gain_db;
    if (binaural) {
        config.output = DEKOPHONY_STREAM_OUT_BINAURAL;
        config.personalized_headphone_path = settings.personalized_headphone_path;
        config.binaural_mode = settings.binaural_mode;
        config.rosella_filterbank = settings.rosella_filterbank;
        config.tail_seconds = settings.binaural_tail_seconds;
        config.object_delay_samples = settings.object_delay_samples;
    } else {
        config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
        config.layout = settings.speaker_layout_name;
        config.metadata_offset = settings.speaker_metadata_offset;
    }
    stream::Stream stream;
    status = stream.create(config);
    if (!status.ok()) { return error(status.message()); }
    const auto channels = stream.info().output_channels;
    if (!output_rate) { output_rate = wav.sample_rate; }
    if (output_rate > std::numeric_limits<std::uint32_t>::max() / (channels * sizeof(float))) {
        return error("--output-rate exceeds the WAV byte rate limit");
    }
    const bool quiet = (settings.flags & DEKOPHONY_TASK_F_QUIET) != 0;
    if (!quiet) {
        std::printf("[wav] %s (%s, %u Hz) -> %s (%s, %u Hz)\n", settings.input_path,
                    config.pcm_layout.c_str(), wav.sample_rate, settings.output_path,
                    binaural ? "binaural" : config.layout.c_str(), output_rate);
    }
    if (dry_run) { return 0; }

    status = convert_rate(wav.samples, wav.channels, wav.sample_rate, kRate);
    if (!status.ok()) { return error(status.message(), 1); }
    std::size_t samples = wav.samples.size() / wav.channels;
    if (settings.duration_frames && settings.duration_frames <= samples / audio::kFrameSamples) {
        samples = static_cast<std::size_t>(settings.duration_frames) * audio::kFrameSamples;
    }
    std::vector<float> pcm;
    pcm.reserve(samples * channels);
    status = render(stream, wav, samples, pcm);
    if (!status.ok()) { return error(status.message(), 1); }
    // The stream pads its last block to 1536. A speaker WAV ends with the
    // programme. A headphone WAV retains the original tool's complete tail.
    if (!binaural) {
        if (pcm.size() < samples * channels) { return error("incomplete speaker output", 1); }
        pcm.resize(samples * channels);
    }
    status = convert_rate(pcm, channels, kRate, output_rate);
    if (!status.ok()) { return error(status.message(), 1); }

    fs::create_directories(output.parent_path(), ec);
    if (ec) { return error("cannot create WAV output directory: " + ec.message(), 1); }
    std::uint32_t format = settings.output_format;
    status = write_output(settings, pcm, channels, output_rate, format);
    if (!status.ok()) { return error(status.message(), 1); }
    if (!quiet) {
        std::printf("[wav] %u channels, %zu samples per channel, %s\n", channels,
                    pcm.size() / channels, format == DEKOPHONY_FORMAT_PCM24 ? "int24" : "float32");
    }
    return 0;
}

}  // namespace dekophony::cli
