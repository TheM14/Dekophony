#pragma once

#include <memory>
#include <string>

#include "dekophony/core_pcm.h"
#include "dekophony/status.h"

namespace dekophony::decoder {

struct DecodeRequest {
    std::string elementary_path;  // UTF-8, starting at the first syncframe
    audio::CoreLayout layout = audio::CoreLayout::Unknown;
    std::uint64_t frame_count = 0;  // complete input, not a playback limit
    double dynamic_range_scale = 0.0;
    std::int32_t target_level = 0;
    std::uint64_t frame_limit = 0;  // optional playback prefix, zero reads all
};

// One session per elementary stream. Only the caller owns the returned PCM.
// read() returns success + eof=true after the last frame. Only a successful
// non-EOF read produces a frame. Close or reopen after an error.
class Decoder {
public:
    virtual ~Decoder() = default;
    virtual Status check() const { return Status::success(); }
    virtual Status open(const DecodeRequest& request) = 0;
    virtual Status read(audio::CorePcmFrame& frame, bool& eof) = 0;
    virtual void close() = 0;

    // A borrowed frame lasts until the next decoder call. Native backends
    // implementing read() alone use caller-owned storage as before.
    virtual Status read_view(audio::CorePcmFrame& storage, audio::CorePcmView& frame, bool& eof) {
        auto status = read(storage, eof);
        frame = status.ok() && !eof ? storage.view() : audio::CorePcmView{};
        return status;
    }
};

std::unique_ptr<Decoder> make_default_decoder();
std::unique_ptr<Decoder> make_pcm_reader(std::string interleaved_f32le_path);

}  // namespace dekophony::decoder
