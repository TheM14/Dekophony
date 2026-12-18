#include "api/frontend_io.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include "atmos_backend.h"
#include "dekophony_multichannel_pcm.h"
#include "foundation/status.h"
#include "task/wav_writer.h"
#include "task/pcm_spool.h"

namespace fs = std::filesystem;
namespace fs_utf8 = dekophony::fs_utf8;

struct dekophony_frontend_wav {
    std::string destination, directory, path;
    std::uint32_t channels = 0, format = 0, action = 0;
    dekophony::task::RenderedPcmSpool spool;
    dekophony::io::WavWriter writer;
};

namespace {

dekophony_error finish(const dekophony::Status& status) {
    dekophony::record_error_detail(status);
    return status.code();
}

dekophony_error invalid(const char* message) {
    return finish(dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT,
                                          dekophony::stage::kOutput, message));
}

}  // namespace

extern "C" {

dekophony_error DEKOPHONY_CALL dekophony_frontend_damf_path(
    const char* requested, const char* report, char* manifest, std::size_t capacity) {
    if (!requested || !manifest) { return invalid("missing DAMF path"); }
    const auto path = dekophony::atmos::damf_manifest_path(requested);
    if (capacity <= path.size()) { return invalid("insufficient DAMF path buffer"); }
    if (report && dekophony::atmos_backend::is_damf_member(path, report)) {
        return invalid("--report-json would overwrite part of the DAMF master");
    }
    std::memcpy(manifest, path.c_str(), path.size() + 1u);
    return finish(dekophony::Status::success());
}

const char* DEKOPHONY_CALL dekophony_frontend_pcm_layout(
    std::uint32_t index, std::size_t* name_size, std::uint32_t* channels) {
    if (!name_size || !channels) { return nullptr; }
    const auto* name = dekophony_multichannel_pcm_layout(index, channels);
    if (name) { *name_size = std::strlen(name); }
    return name;
}

dekophony_error DEKOPHONY_CALL dekophony_frontend_write_wav(
    const char* path, const float* pcm, std::size_t samples, std::uint32_t channels,
    std::uint32_t rate, std::uint32_t clip_action, std::uint32_t* format) {
    if (!path || !pcm || !format || *format > DEKOPHONY_FORMAT_PCM24 ||
        !channels || channels > 0xffffu / sizeof(float) || !rate ||
        rate > std::numeric_limits<std::uint32_t>::max() / (channels * sizeof(float)) ||
        samples > std::numeric_limits<std::size_t>::max() / (channels * sizeof(float))) {
        return invalid("invalid WAV output arguments");
    }
    double peak = 0;
    std::uint64_t over = 0;
    if (*format == DEKOPHONY_FORMAT_PCM24) {
        for (std::size_t i = 0; i < samples * channels; i += channels) {
            double frame_peak = 0;
            for (std::size_t c = 0; c < channels; ++c) {
                frame_peak = std::max(frame_peak, std::abs(static_cast<double>(pcm[i + c])));
            }
            peak = std::max(peak, frame_peak);
            if (frame_peak > 1.0) { ++over; }
        }
    }
    auto status = dekophony::io::select_wav_format(*format, clip_action, peak, over, format);
    if (!status.ok()) { return finish(status); }

    dekophony::io::WavWriter writer;
    const auto type = *format == DEKOPHONY_FORMAT_PCM24
                          ? dekophony::io::SampleFormat::Int24 : dekophony::io::SampleFormat::Float32;
    status = writer.open(path, channels, rate, type, samples);
    if (!status.ok()) { return finish(status); }
    constexpr std::size_t kBlock = 4096;
    for (std::size_t i = 0; i < samples; i += kBlock) {
        status = writer.write(pcm + i * channels, std::min(kBlock, samples - i));
        if (!status.ok()) { return finish(status); }
    }
    return finish(writer.finalize());
}

dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_open(
    const dekophony_task_config* settings, std::uint32_t channels, dekophony_frontend_wav** out) try {
    if (!settings || settings->struct_size != sizeof(*settings) ||
        settings->struct_version != DEKOPHONY_TASK_CONFIG_VERSION || !settings->output_path ||
        !channels || channels > 0xffffu / sizeof(float) || !out ||
        settings->output_format > DEKOPHONY_FORMAT_PCM24) {
        return invalid("invalid WAV arguments");
    }
    *out = nullptr;
    std::unique_ptr<dekophony_frontend_wav, decltype(&dekophony_frontend_wav_destroy)> wav(
        new dekophony_frontend_wav, dekophony_frontend_wav_destroy);
    wav->destination = settings->output_path;
    wav->channels = channels;
    wav->format = settings->output_format;
    wav->action = settings->clip_action;
    // Keep an existing output intact until the entire stream has been validated.
    const auto parent = fs_utf8::to_path(wav->destination).parent_path();
    wav->directory = fs_utf8::private_directory(fs_utf8::from_path(parent));
    if (wav->directory.empty()) {
        return finish(dekophony::Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, "wav",
                                               "cannot create temporary output directory"));
    }
    wav->path = fs_utf8::from_path(fs_utf8::to_path(wav->directory) / "output.wav");
    // Only int24 needs the peak of the complete programme before packing.
    const auto status = wav->format == DEKOPHONY_FORMAT_PCM24
        ? wav->spool.open(wav->path + ".f32", channels, false, 0)
        : wav->writer.open(wav->path, channels, 48000, dekophony::io::SampleFormat::Float32,
                           dekophony::io::WavWriter::kUnknownFrames);
    if (status.ok()) { *out = wav.release(); }
    return finish(status);
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_write(
    dekophony_frontend_wav* wav, const float* pcm, std::size_t samples) try {
    if (!wav || !pcm || samples > std::numeric_limits<std::size_t>::max() / (wav->channels * sizeof(float))) {
        return invalid("invalid WAV buffer");
    }
    return finish(wav->format == DEKOPHONY_FORMAT_PCM24 ? wav->spool.write(pcm, samples)
                                                        : wav->writer.write(pcm, samples));
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

dekophony_error DEKOPHONY_CALL dekophony_frontend_wav_finish(
    dekophony_frontend_wav* wav, std::uint32_t* format) try {
    if (!wav || !format) { return invalid("missing WAV output or format"); }
    *format = wav->format;
    if (wav->format == DEKOPHONY_FORMAT_PCM24) {
        auto status = dekophony::io::select_wav_format(wav->format, wav->action, wav->spool.peak(),
                                                      wav->spool.over_unity_frames(), format);
        if (!status.ok()) { return finish(status); }
        const auto type = *format == DEKOPHONY_FORMAT_PCM24
            ? dekophony::io::SampleFormat::Int24 : dekophony::io::SampleFormat::Float32;
        status = wav->writer.open(wav->path, wav->channels, 48000, type, wav->spool.position());
        if (status.ok()) { status = wav->spool.copy_to(&wav->writer, wav->spool.position()); }
        if (!status.ok()) { return finish(status); }
    }
    const auto status = wav->writer.finalize();
    if (!status.ok()) { return finish(status); }
    std::error_code ec;
    fs::rename(fs_utf8::to_path(wav->path), fs_utf8::to_path(wav->destination), ec);
    if (ec) {
        return finish(dekophony::Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, "wav",
                                               "cannot replace " + wav->destination + ": " + ec.message()));
    }
    return finish(status);
} catch (const std::bad_alloc&) { return DEKOPHONY_ERR_OUT_OF_MEMORY; }
  catch (...) { return DEKOPHONY_ERR_INTERNAL; }

void DEKOPHONY_CALL dekophony_frontend_wav_destroy(dekophony_frontend_wav* wav) {
    if (!wav) { return; }
    auto directory = std::move(wav->directory);
    delete wav;
    fs_utf8::remove_temporary_file(directory, "output.wav");
}

}  // extern "C"
