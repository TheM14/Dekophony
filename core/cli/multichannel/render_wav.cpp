#include "render_wav.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

#include "api/frontend_io.h"
#include "dekophony/core_pcm.h"
#include "dekophony_stream.h"
#include "foundation/fs_utf8.h"
#include "pcm_resampler.h"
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
dekophony_error render(dekophony_stream* stream, const io::WavAudio& wav, std::size_t samples,
                       std::uint32_t output_kind, std::uint32_t channels,
                       std::vector<float>& output) {
    constexpr std::uint32_t kBatch = 8 * audio::kFrameSamples;
    dekophony_stream_buffer in{}, out{};
    in.struct_size = out.struct_size = sizeof(in);
    in.struct_version = out.struct_version = DEKOPHONY_ABI_VERSION;
    in.kind = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    in.sample_rate = kRate;
    in.channels = wav.channels;
    out.kind = output_kind;
    out.channels = channels;
    out.sample_rate = kRate;
    dekophony_stream_status_info info{};
    info.struct_size = sizeof(info);
    info.struct_version = DEKOPHONY_ABI_VERSION;
    for (std::size_t start = 0; start < samples;) {
        in.pcm = wav.samples.data() + start * wav.channels;
        in.sample_count = static_cast<std::uint32_t>(std::min<std::size_t>(kBatch, samples - start));
        std::uint32_t taken = 0;
        auto code = dekophony_stream_push(stream, &in, &taken, nullptr);
        if (code != DEKOPHONY_OK) { return code; }
        if (!taken || taken > in.sample_count) { return DEKOPHONY_ERR_STATE; }
        start += taken;
        if (start == samples) {
            code = dekophony_stream_flush(stream);
            if (code != DEKOPHONY_OK) { return code; }
        }
        code = dekophony_stream_status(stream, &info);
        if (code != DEKOPHONY_OK) { return code; }
        if (info.buffered_samples > (output.max_size() - output.size()) / channels) {
            return DEKOPHONY_ERR_OUT_OF_MEMORY;
        }
        // Pull straight into CLI-owned storage, including any queued tail.
        const auto offset = output.size();
        auto remaining = static_cast<std::size_t>(info.buffered_samples);
        output.resize(offset + remaining * channels);
        while (remaining) {
            out.sample_count = static_cast<std::uint32_t>(std::min<std::size_t>(kBatch, remaining));
            out.out_pcm = output.data() + (output.size() - remaining * channels);
            code = dekophony_stream_pull(stream, &out, nullptr);
            if (code != DEKOPHONY_OK) { return code; }
            if (!out.sample_count || out.sample_count > remaining) { return DEKOPHONY_ERR_STATE; }
            remaining -= out.sample_count;
        }
    }
    return DEKOPHONY_OK;
}

int library_error(dekophony_error code, int exit_code = 1) {
    const char* detail = dekophony_last_error_detail();
    return error(detail && *detail ? detail : dekophony_error_name(code), exit_code);
}

// The DLL owns the table. Copy the selected name before configuring the stream.
std::string_view layout_at(std::uint32_t index, std::uint32_t& channels) {
    std::size_t length = 0;
    const auto* name = dekophony_frontend_pcm_layout(index, &length, &channels);
    return name ? std::string_view(name, length) : std::string_view{};
}

std::string resolve_layout(const std::string& requested, std::uint32_t count) {
    for (std::uint32_t i = 0;; ++i) {
        std::uint32_t channels = 0;
        const auto name = layout_at(i, channels);
        if (name.empty()) { return {}; }
        if (channels == count && (requested == "auto" || name == requested)) {
            return std::string(name);
        }
    }
}

}  // namespace

void list_input_layouts() {
    for (std::uint32_t i = 0;; ++i) {
        std::uint32_t channels = 0;
        const auto name = layout_at(i, channels);
        if (name.empty()) { return; }
        std::printf("%.*s: %u channels\n", static_cast<int>(name.size()), name.data(), channels);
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
    const auto layout = resolve_layout(input_layout, wav.channels);
    if (layout.empty()) {
        return error("unsupported --input-layout " + input_layout + " for a " +
                     std::to_string(wav.channels) + "-channel WAV (expected 2.0, 5.1 or 7.1)");
    }
    const bool binaural = settings.operation == DEKOPHONY_OP_BINAURAL;
    dekophony_stream_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_ABI_VERSION;
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.pcm_layout = layout.c_str();
    config.gain_db = settings.gain_db;
    config.output = binaural ? DEKOPHONY_STREAM_OUT_BINAURAL : DEKOPHONY_STREAM_OUT_SPEAKER;
    config.personalized_headphone_path = settings.personalized_headphone_path;
    config.binaural_mode = settings.binaural_mode;
    config.rosella_filterbank = settings.rosella_filterbank;
    config.binaural_tail_seconds = settings.binaural_tail_seconds;
    config.reserved_binaural_flags = DEKOPHONY_STREAM_F_EXPLICIT_TAIL;
    config.object_delay_samples = settings.object_delay_samples;
    config.speaker_layout_name = settings.speaker_layout_name;
    config.speaker_metadata_offset = settings.speaker_metadata_offset;

    dekophony_stream* raw = nullptr;
    auto code = dekophony_stream_create(&config, &raw);
    if (code != DEKOPHONY_OK) { return library_error(code, 2); }
    std::unique_ptr<dekophony_stream, decltype(&dekophony_stream_destroy)> stream(
        raw, dekophony_stream_destroy);
    dekophony_stream_status_info info{};
    info.struct_size = sizeof(info);
    info.struct_version = DEKOPHONY_ABI_VERSION;
    code = dekophony_stream_status(stream.get(), &info);
    if (code != DEKOPHONY_OK) { return library_error(code); }
    const auto channels = info.output_channels;
    if (!channels) { return error("no output channels", 1); }
    if (!output_rate) { output_rate = wav.sample_rate; }
    if (output_rate > std::numeric_limits<std::uint32_t>::max() / (channels * sizeof(float))) {
        return error("--output-rate exceeds the WAV byte rate limit");
    }
    const bool quiet = (settings.flags & DEKOPHONY_TASK_F_QUIET) != 0;
    if (!quiet) {
        std::printf("[wav] %s (%s, %u Hz) -> %s (%s, %u Hz)\n", settings.input_path,
                    config.pcm_layout, wav.sample_rate, settings.output_path,
                    binaural ? "binaural" : config.speaker_layout_name, output_rate);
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
    code = render(stream.get(), wav, samples, config.output, channels, pcm);
    if (code != DEKOPHONY_OK) { return library_error(code); }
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
    code = dekophony_frontend_write_wav(settings.output_path, pcm.data(), pcm.size() / channels,
                                       channels, output_rate, settings.clip_action, &format);
    if (code != DEKOPHONY_OK) { return library_error(code); }
    if (!quiet) {
        std::printf("[wav] %u channels, %zu samples per channel, %s\n", channels,
                    pcm.size() / channels, format == DEKOPHONY_FORMAT_PCM24 ? "int24" : "float32");
    }
    return 0;
}

}  // namespace dekophony::cli
