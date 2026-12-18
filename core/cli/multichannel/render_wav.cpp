#include "render_wav.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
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
template<class Read, class Write>
dekophony_error render(dekophony_stream* stream, std::uint32_t input_channels,
                       std::uint32_t output_kind, std::uint32_t channels,
                       Read read, Write write, std::uint64_t& written) {
    dekophony_stream_buffer in{}, out{};
    in.struct_size = out.struct_size = sizeof(in);
    in.struct_version = out.struct_version = DEKOPHONY_ABI_VERSION;
    in.kind = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    in.channels = input_channels;
    in.sample_rate = out.sample_rate = kRate;
    out.kind = output_kind;
    out.channels = channels;
    std::vector<float> buffer(audio::kFrameSamples * channels);
    out.out_pcm = buffer.data();
    const bool speaker = output_kind == DEKOPHONY_STREAM_OUT_SPEAKER;
    std::uint64_t received = 0;
    for (;;) {
        const auto block = read();
        dekophony_error code;
        if (!block.empty()) {
            in.pcm = block.data();
            in.sample_count = static_cast<std::uint32_t>(block.size() / input_channels);
            std::uint32_t taken = 0;
            code = dekophony_stream_push(stream, &in, &taken, nullptr);
            if (code != DEKOPHONY_OK) { return code; }
            if (taken != in.sample_count) { return DEKOPHONY_ERR_STATE; }
            received += taken;
        } else {
            if (!received) { throw std::runtime_error("empty PCM input"); }
            code = dekophony_stream_flush(stream);
            if (code != DEKOPHONY_OK) { return code; }
        }
        for (;;) {
            out.sample_count = audio::kFrameSamples;
            code = dekophony_stream_pull(stream, &out, nullptr);
            if (code != DEKOPHONY_OK) { return code; }
            if (!out.sample_count) { break; }
            // Trim only speaker padding. Rosella retains its complete tail.
            const auto count = speaker ? std::min<std::uint64_t>(received - written, out.sample_count)
                                       : out.sample_count;
            code = write(buffer.data(), static_cast<std::size_t>(count));
            if (code != DEKOPHONY_OK) { return code; }
            written += count;
        }
        if (block.empty()) { break; }
    }
    return speaker && written != received ? DEKOPHONY_ERR_STATE : DEKOPHONY_OK;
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

// A header supplies the count, while headerless PCM supplies the layout name.
std::string resolve_layout(const std::string& requested, std::uint16_t& count) {
    for (std::uint32_t i = 0;; ++i) {
        std::uint32_t channels = 0;
        const auto name = layout_at(i, channels);
        if (name.empty()) { return {}; }
        if ((!count || channels == count) && (name == requested || (count && requested == "auto"))) {
            count = static_cast<std::uint16_t>(channels);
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
               std::uint32_t output_rate, bool dry_run, std::istream* pipe, bool raw_f32) {
    namespace fs = std::filesystem;
    const auto output = fs_utf8::to_path(settings.output_path);
    std::error_code ec;
    if ((!pipe && fs::equivalent(output, fs_utf8::to_path(settings.input_path), ec)) ||
        (settings.personalized_headphone_path &&
         fs::equivalent(output, fs_utf8::to_path(settings.personalized_headphone_path), ec))) {
        return error("WAV output would overwrite an input file");
    }
    if (fs::is_directory(output, ec)) { return error("WAV output is a directory"); }

    io::WavAudio wav;
    std::optional<io::PcmReader> reader;
    Status status;
    if (pipe) {
        reader.emplace(*pipe);
        if (!raw_f32) {
            status = reader->open_wav(true);
            if (!status.ok()) { return error(status.message()); }
            wav.channels = reader->channels();
            wav.sample_rate = reader->rate();
            if (wav.sample_rate != kRate) { return error("PCM stdin requires 48000 Hz input"); }
        }
    } else {
        status = io::read_wav_file(settings.input_path, &wav);
        if (!status.ok()) { return error(status.message()); }
    }
    const auto layout = resolve_layout(input_layout, wav.channels);
    if (layout.empty()) {
        if (raw_f32) { return error("unsupported f32le layout: " + input_layout); }
        return error("unsupported --input-layout " + input_layout + " for a " +
                     std::to_string(wav.channels) + "-channel WAV (expected 2.0, 5.1 or 7.1)");
    }
    if (raw_f32) {
        reader->open_f32le(wav.channels);
        wav.sample_rate = reader->rate();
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

    fs::create_directories(output.parent_path(), ec);
    if (ec) { return error("cannot create WAV output directory: " + ec.message(), 1); }

    using Writer = std::unique_ptr<dekophony_frontend_wav, decltype(&dekophony_frontend_wav_destroy)>;
    Writer writer(nullptr, dekophony_frontend_wav_destroy);
    std::vector<float> pcm;
    if (pipe) {
        dekophony_frontend_wav* handle = nullptr;
        code = dekophony_frontend_wav_open(&settings, channels, &handle);
        if (code != DEKOPHONY_OK) { return library_error(code); }
        writer.reset(handle);
    } else {
        status = convert_rate(wav.samples, wav.channels, wav.sample_rate, kRate);
        if (!status.ok()) { return error(status.message(), 1); }
        auto samples = wav.samples.size() / wav.channels;
        if (settings.duration_frames && settings.duration_frames <= samples / audio::kFrameSamples) {
            samples = static_cast<std::size_t>(settings.duration_frames) * audio::kFrameSamples;
        }
        pcm.reserve(samples * channels);
    }

    std::vector<float> block;
    std::size_t offset = 0;
    std::uint64_t blocks = 0, written = 0;
    auto read = [&]() -> std::span<const float> {
        if (settings.duration_frames && blocks >= settings.duration_frames) { return {}; }
        ++blocks;
        if (reader) {
            const auto result = reader->read(audio::kFrameSamples, block);
            if (!result.ok()) { throw std::runtime_error(result.message()); }
            return block;
        }
        const auto count = std::min<std::size_t>(wav.samples.size() - offset, audio::kFrameSamples * wav.channels);
        auto next = std::span<const float>(wav.samples).subspan(offset, count);
        offset += count;
        return next;
    };
    auto write = [&](const float* data, std::size_t count) {
        if (writer) { return dekophony_frontend_wav_write(writer.get(), data, count); }
        pcm.insert(pcm.end(), data, data + count * channels);
        return DEKOPHONY_OK;
    };
    code = render(stream.get(), wav.channels, config.output, channels, read, write, written);
    if (code != DEKOPHONY_OK) { return library_error(code); }

    std::uint32_t format = settings.output_format;
    if (writer) {
        code = dekophony_frontend_wav_finish(writer.get(), &format);
    } else {
        status = convert_rate(pcm, channels, kRate, output_rate);
        if (!status.ok()) { return error(status.message(), 1); }
        written = pcm.size() / channels;
        code = dekophony_frontend_write_wav(settings.output_path, pcm.data(), pcm.size() / channels,
                                           channels, output_rate, settings.clip_action, &format);
    }
    if (code != DEKOPHONY_OK) { return library_error(code); }
    if (!quiet) {
        std::printf("[wav] %u channels, %llu samples per channel, %s\n", channels,
                    static_cast<unsigned long long>(written),
                    format == DEKOPHONY_FORMAT_PCM24 ? "int24" : "float32");
    }
    return 0;
}

}  // namespace dekophony::cli
