#include "master_pcm_spool.h"

#include <algorithm>
#include <cmath>

#include "foundation/fs_utf8.h"
#include "foundation/stages.h"
#include "foundation/pcm24.h"

namespace dekophony::atmos {
namespace {

constexpr std::size_t kBlockSamples = 4096;
constexpr double kPeakTargetDbfs = -0.1;

}  // namespace

Status MasterPcmSpool::open(const std::string& output_path) {
    const auto path = output_path + ".spool.f32";
    spool_.reset(fs_utf8::fopen_spool(path, /*private_file=*/true));
    if (!spool_) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput,
                            "cannot create private master PCM spool " + path);
    }
    return Status::success();
}

Status MasterPcmSpool::append(const audio::ObjectAudioFrameView& frame, Statistics& stats) {
    if (!frame.valid()) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "master export expects a valid 48 kHz frame with LFE followed by object planes");
    }
    // Validate the whole frame before consuming any part of it. A caller can
    // correct a bad frame and resubmit it with the same PTS.
    float frame_peak = 0;
    for (const float value : frame.pcm_planar) {
        if (!std::isfinite(value)) {
            return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput, "non-finite master PCM");
        }
        frame_peak = std::max(frame_peak, std::abs(value));
    }
    // Interleave only the real signals so replay is independent of input frame sizes.
    const std::size_t planes = 1u + frame.object_count;
    block_.resize(kBlockSamples * planes);
    for (std::size_t start = 0; start < frame.frame_samples; start += kBlockSamples) {
        const auto count = std::min(kBlockSamples, frame.frame_samples - start);
        for (std::size_t c = 0; c < planes; ++c) {
            const float* src = frame.plane(c) + start;
            for (std::size_t n = 0; n < count; ++n) { block_[n * planes + c] = src[n]; }
        }
        const auto value_count = count * planes;
        if (std::fwrite(block_.data(), sizeof(float), value_count, spool_.get()) != value_count) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write master PCM spool");
        }
    }
    stats.input_peak = std::max(stats.input_peak, static_cast<double>(frame_peak));
    stats.samples += frame.frame_samples;
    return Status::success();
}

Status MasterPcmSpool::write_pcm24(const MasterLayout& layout, ByteOrder order, Statistics& stats,
                                   const std::function<Status(std::string_view)>& sink) {
    if (std::fflush(spool_.get()) != 0 || std::fseek(spool_.get(), 0, SEEK_SET) != 0) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot rewind master PCM spool");
    }
    double program_gain = 1.0;
    if (stats.input_peak > 1.0) {
        program_gain = std::pow(10.0, kPeakTargetDbfs / 20.0) / stats.input_peak;
        stats.attenuation_db = -20.0 * std::log10(program_gain);
    }
    stats.output_peak = static_cast<float>(stats.input_peak * program_gain);
    const unsigned low_byte_index = order == ByteOrder::Little ? 0 : 2;
    auto store_pcm24 = [low_byte_index, program_gain](char* p, float value) {
        const auto bits = io::pcm24_bits(static_cast<float>(value * program_gain));
        p[low_byte_index] = static_cast<char>(bits & 0xffu);
        p[1] = static_cast<char>((bits >> 8) & 0xffu);
        p[2 - low_byte_index] = static_cast<char>((bits >> 16) & 0xffu);
    };
    const auto& bed = layout.bed;
    const std::size_t planes = 1u + layout.routes.size();
    const bool split = layout.objects.size() != layout.routes.size();
    std::vector<std::size_t> cursors(layout.routes.size());
    const std::size_t interleaved_frame_bytes = 3u * layout.tracks();
    std::string packed(kBlockSamples * interleaved_frame_bytes, '\0');
    for (auto remaining = stats.samples; remaining > 0;) {
        const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, kBlockSamples));
        const auto value_count = count * planes;
        if (std::fread(block_.data(), sizeof(float), value_count, spool_.get()) != value_count) {
            return Status::fail(DEKOPHONY_ERR_IO, stage::kOutput, "cannot read master PCM spool");
        }
        // A previously active track may be silent throughout the next block.
        if (split) { std::fill_n(packed.data(), count * interleaved_frame_bytes, '\0'); }
        for (std::size_t n = 0; n < count; ++n) {
            const float* src = block_.data() + n * planes;
            char* row = packed.data() + n * interleaved_frame_bytes;
            // Silent bed columns remain zero in the reusable output buffer.
            store_pcm24(row + 3u * bed.lfe, src[0]);
            if (!split) {
                for (unsigned i = 0; i < layout.routes.size(); ++i) {
                    store_pcm24(row + 3u * bed.object_track(i), src[i + 1]);
                }
                continue;
            }
            const auto sample = static_cast<std::int64_t>(stats.samples - remaining + n);
            for (unsigned i = 0; i < layout.routes.size(); ++i) {
                const auto& routes = layout.routes[i];
                auto& cursor = cursors[i];
                if (cursor + 1 < routes.size() && routes[cursor + 1].start <= sample) { ++cursor; }
                store_pcm24(row + 3u * bed.object_track(routes[cursor].track), src[i + 1]);
            }
        }
        const auto status = sink(std::string_view(packed.data(), count * interleaved_frame_bytes));
        if (!status.ok()) { return status; }
        remaining -= count;
    }
    spool_.reset();
    return Status::success();
}

}  // namespace dekophony::atmos
