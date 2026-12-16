#include "api/frontend_io.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

#include "dekophony/atmos_master_exporter.h"
#include "dekophony/multichannel_pcm.h"
#include "foundation/status.h"
#include "task/wav_writer.h"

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
    if (report && dekophony::atmos::is_damf_member(path, report)) {
        return invalid("--report-json would overwrite part of the DAMF master");
    }
    std::memcpy(manifest, path.c_str(), path.size() + 1u);
    return finish(dekophony::Status::success());
}

const char* DEKOPHONY_CALL dekophony_frontend_pcm_layout(
    std::uint32_t index, std::size_t* name_size, std::uint32_t* channels) {
    const auto layouts = dekophony::multichannel::layouts();
    if (!name_size || !channels || index >= layouts.size()) { return nullptr; }
    const auto& layout = layouts[index];
    *name_size = layout.name.size();
    *channels = static_cast<std::uint32_t>(layout.channels.size());
    return layout.name.data();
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

}  // extern "C"
