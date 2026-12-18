#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <vector>

#include "foundation/fs_utf8.h"
#include "wav_writer.h"

namespace dekophony::task {

// Retain rendered float32 until the programme peak and tail length are known.
class RenderedPcmSpool {
public:
    RenderedPcmSpool() = default;
    RenderedPcmSpool(const RenderedPcmSpool&) = delete;
    RenderedPcmSpool& operator=(const RenderedPcmSpool&) = delete;
    ~RenderedPcmSpool() { close(); }

    Status open(const std::string& path, std::uint32_t channels, bool trim, double threshold) {
        path_ = path;
        channels_ = channels;
        trim_ = trim;
        threshold_ = threshold;
        // Remove only a stale spool at the requested path.
        if (fs_utf8::exists(path)) {
            std::error_code ignored;
            std::filesystem::remove(fs_utf8::to_path(path), ignored);
        }
        file_ = fs_utf8::fopen_spool(path);
        if (file_ == nullptr) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput, "cannot open " + path);
        }
        return Status::success();
    }

    // The declared sample budget; write() refuses to grow past it.
    void set_limit(std::uint64_t frames) { limit_frames_ = frames; }

    Status write(const float* interleaved, std::size_t frames) {
        if (frames == 0u || file_ == nullptr) {
            return Status::success();
        }
        // The declared budget is a hard stop: a renderer that overproduces must fail
        // here, not after writing an unbounded spool.
        if (limit_frames_ != 0u && position_ + frames > limit_frames_) {
            return Status::fail(DEKOPHONY_ERR_RENDER_FAILED, stage::kOutput,
                                "binaural output exceeded its declared budget: " +
                                    std::to_string(position_ + frames) + " > " +
                                    std::to_string(limit_frames_) + " samples");
        }
        for (std::size_t index = 0; index < frames; ++index) {
            double peak_across_channels = 0.0;
            for (std::uint32_t channel = 0; channel < channels_; ++channel) {
                const double value =
                    std::abs(static_cast<double>(interleaved[index * channels_ + channel]));
                peak_across_channels = std::max(peak_across_channels, value);
            }
            peak_ = std::max(peak_, peak_across_channels);
            if (peak_across_channels > 1.0) {
                ++over_unity_frames_;
            }
            if (trim_ && peak_across_channels > threshold_) {
                last_above_ = position_ + index;
                any_above_ = true;
            }
        }
        const std::size_t count = frames * channels_;
        if (std::fwrite(interleaved, sizeof(float), count, file_) != count) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write the PCM spool");
        }
        position_ += frames;
        return Status::success();
    }

    // Trailing near-silence is dropped, but never below `minimum` frames.
    std::uint64_t frames_to_keep(std::uint64_t minimum) const {
        if (!trim_) {
            return position_;
        }
        const std::uint64_t last = any_above_ ? last_above_ + 1u : 0u;
        return std::min(position_, std::max(minimum, last));
    }

    // `report` is called with (frames written so far, total) so a long finalize is
    // visibly alive instead of looking hung.
    Status copy_to(io::WavWriter* writer, std::uint64_t keep,
                   const std::function<void(std::uint64_t, std::uint64_t)>& report = {}) {
        if (file_ == nullptr) {
            return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "the PCM spool is closed");
        }
        if (std::fflush(file_) != 0 || std::fseek(file_, 0, SEEK_SET) != 0) {
            return Status::fail(DEKOPHONY_ERR_IO, stage::kOutput, "cannot rewind the PCM spool");
        }
        constexpr std::size_t kBlockFrames = 4096;
        std::vector<float> block(kBlockFrames * channels_);
        std::uint64_t remaining = keep;
        while (remaining > 0u) {
            const std::size_t frames =
                static_cast<std::size_t>(std::min<std::uint64_t>(remaining, kBlockFrames));
            const std::size_t count = frames * channels_;
            if (std::fread(block.data(), sizeof(float), count, file_) != count) {
                return Status::fail(DEKOPHONY_ERR_IO, stage::kOutput, "cannot read the PCM spool");
            }
            const Status written = writer->write(block.data(), frames);
            if (!written.ok()) {
                return written;
            }
            remaining -= frames;
            if (report) {
                report(keep - remaining, keep);
            }
        }
        return Status::success();
    }

    double peak() const { return peak_; }
    std::uint64_t over_unity_frames() const { return over_unity_frames_; }
    std::uint64_t position() const { return position_; }

    void close() {
        if (file_ != nullptr) {
            std::fclose(file_);
            file_ = nullptr;
            fs_utf8::remove(path_);
        }
    }

private:
    std::FILE* file_ = nullptr;
    std::string path_;
    std::uint32_t channels_ = 0;
    bool trim_ = false;
    double threshold_ = 0.0;
    double peak_ = 0.0;
    std::uint64_t over_unity_frames_ = 0;
    std::uint64_t position_ = 0;
    std::uint64_t last_above_ = 0;
    std::uint64_t limit_frames_ = 0;
    bool any_above_ = false;
};

}  // namespace dekophony::task
