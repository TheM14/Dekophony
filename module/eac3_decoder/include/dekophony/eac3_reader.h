#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "dekophony/error.h"

namespace dekophony::eac3 {

// One syncframe and its transport header. Dependent ids are scoped
// to the preceding independent stream.
struct Frame {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t offset = 0;  // byte offset of the frame start in the fed stream
    std::uint8_t codec = 0;  // 0 = AC-3, 1 = E-AC-3
    std::uint8_t strmtyp = 0;
    std::uint8_t substreamid = 0;
    std::uint8_t acmod = 0;
    std::uint8_t lfeon = 0;
    std::uint8_t bsid = 0;
    std::uint8_t has_chanmap = 0;
    std::uint16_t chanmap = 0;

    // Assigned by FrameReader. All substreams of one audio frame share this index.
    std::uint64_t audio_frame_index = 0;
};

// Parses the syncframe header at `offset`.  Returns false when the syncword is
// missing or the declared size cannot be derived. A null `out` only checks
// the header. AC-3 and E-AC-3 are told apart by bsid (bits 40..44): <= 8 is
// AC-3, whose frame size comes from fscod/frmsizecod, everything above is E-AC-3.
bool parse_syncframe_header(const std::uint8_t* data, std::size_t size, std::size_t offset,
                            Frame* out);

struct SkipField {
    std::size_t start_bit, bytes;
};

// Nonempty skipfld ranges in audio block order, relative to one syncframe.
// Invalid frames return no ranges. No PCM synthesis or decoder state is needed.
std::vector<SkipField> read_skip_fields(std::span<const std::uint8_t> frame);

class FrameReader {
public:
    enum class Next {
        Ok,
        End,
        Fail
    };

    FrameReader() = default;
    FrameReader(const std::uint8_t* data, std::size_t size) {
        push(data, size);
        finish();
    }

    // Appends bytes to the internal buffer (used in incremental mode).
    void push(const std::uint8_t* data, std::size_t size);

    // After finish(), next() reports a partial final frame as an error.
    void finish() { finished_ = true; }

    // Frame::data borrows the input buffer until the next push or destruction.
    Next next(Frame* out);

    dekophony_error error() const { return error_; }
    const std::string& error_message() const { return message_; }

    std::size_t frames_emitted() const { return frames_emitted_; }
    std::size_t stream_offset() const { return stream_offset_; }

    // Return the declared length only if the entire syncframe is available.
    static dekophony_error frame_bytes(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t* out_frame_bytes);

    static constexpr std::uint16_t kSyncword = 0x0B77;

private:
    void compact();
    void fail(dekophony_error code, std::string message);

    // Retained to preserve the layout of the shared C++ reader.
    std::vector<std::array<std::uint8_t, 3>> substreams_;
    std::uint64_t audio_frame_index_ = 0;
    std::vector<std::uint8_t> buffer_;
    std::size_t consumed_ = 0;      // bytes of buffer_ already turned into frames
    std::size_t base_offset_ = 0;
    bool finished_ = false;
    bool failed_ = false;
    dekophony_error error_ = DEKOPHONY_OK;
    std::string message_;
    std::size_t frames_emitted_ = 0;
    std::size_t stream_offset_ = 0;
};

}  // namespace dekophony::eac3
