#include "master_pcm.h"

#include <algorithm>
#include <cmath>

#include "foundation/fs_utf8.h"
#include "foundation/stages.h"
#include "foundation/pcm24.h"

namespace joc::atmos {
namespace {

constexpr std::size_t kPlanes = 1 + kObjectCount;
constexpr std::size_t kBlockSamples = 4096;
constexpr double kTargetDbfs = -0.1;

}  // namespace

Status MasterPcm::open(const std::string& output_path) {
    const auto path = output_path + ".spool.f32";
    spool_.reset(fs_utf8::fopen_spool(path, /*private_file=*/true));
    if (!spool_) {
        return Status::fail(JOC_ERR_OUTPUT_OPEN, stage::kOutput,
                            "cannot create private master PCM spool " + path);
    }
    block_.resize(kBlockSamples * kPlanes);
    return Status::success();
}

Status MasterPcm::append(const audio::ObjectAudioFrame& frame, Statistics& stats) {
    if (!frame.valid() || frame.object_count != kObjectCount) {
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "master export expects LFE and 15 object planes at 48 kHz");
    }
    // Validate the whole frame before consuming any part of it. A caller can
    // correct a bad frame and resubmit it with the same PTS.
    float peak = 0;
    for (const float value : frame.pcm_planar) {
        if (!std::isfinite(value)) {
            return Status::fail(JOC_ERR_INVALID_ARGUMENT, stage::kOutput, "non-finite master PCM");
        }
        peak = std::max(peak, std::abs(value));
    }
    // Interleave only the real signals so replay is independent of input frame sizes.
    for (std::size_t start = 0; start < frame.frame_samples; start += kBlockSamples) {
        const auto count = std::min(kBlockSamples, frame.frame_samples - start);
        for (std::size_t c = 0; c < kPlanes; ++c) {
            const float* src = frame.plane(c) + start;
            for (std::size_t n = 0; n < count; ++n) { block_[n * kPlanes + c] = src[n]; }
        }
        const auto values = count * kPlanes;
        if (std::fwrite(block_.data(), sizeof(float), values, spool_.get()) != values) {
            return Status::fail(JOC_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write master PCM spool");
        }
    }
    stats.input_peak = std::max(stats.input_peak, static_cast<double>(peak));
    stats.samples += frame.frame_samples;
    return Status::success();
}

Status MasterPcm::write_to(const BedLayout& bed, ByteOrder order, Statistics& stats,
                           const std::function<Status(std::string_view)>& sink) {
    if (std::fflush(spool_.get()) != 0 || std::fseek(spool_.get(), 0, SEEK_SET) != 0) {
        return Status::fail(JOC_ERR_OUTPUT_WRITE, stage::kOutput, "cannot rewind master PCM spool");
    }
    double gain = 1.0;
    if (stats.input_peak > 1.0) {
        gain = std::pow(10.0, kTargetDbfs / 20.0) / stats.input_peak;
        stats.attenuation_db = -20.0 * std::log10(gain);
    }
    stats.output_peak = static_cast<float>(stats.input_peak * gain);
    const unsigned lo = order == ByteOrder::Little ? 0 : 2;
    auto store = [lo, gain](char* p, float value) {
        const auto bits = io::pcm24_bits(static_cast<float>(value * gain));
        p[lo] = static_cast<char>(bits & 0xffu);
        p[1] = static_cast<char>((bits >> 8) & 0xffu);
        p[2 - lo] = static_cast<char>((bits >> 16) & 0xffu);
    };
    const std::size_t stride = 3u * bed.tracks();
    std::string packed(kBlockSamples * stride, '\0');
    for (auto remaining = stats.samples; remaining > 0;) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, kBlockSamples));
        const auto values = count * kPlanes;
        if (std::fread(block_.data(), sizeof(float), values, spool_.get()) != values) {
            return Status::fail(JOC_ERR_IO, stage::kOutput, "cannot read master PCM spool");
        }
        for (std::size_t n = 0; n < count; ++n) {
            const float* src = block_.data() + n * kPlanes;
            char* row = packed.data() + n * stride;
            // Silent bed columns remain zero in the reusable output buffer.
            store(row + 3u * bed.lfe, src[0]);
            for (unsigned i = 0; i < kObjectCount; ++i) {
                store(row + 3u * bed.object_track(i), src[i + 1]);
            }
        }
        const auto status = sink(std::string_view(packed.data(), count * stride));
        if (!status.ok()) { return status; }
        remaining -= count;
    }
    spool_.reset();
    return Status::success();
}

}  // namespace joc::atmos
