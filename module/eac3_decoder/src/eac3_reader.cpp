#include "dekophony/eac3_reader.h"

#include <algorithm>
#include <utility>

namespace dekophony::eac3 {

namespace {

constexpr std::size_t kHeaderBytes = 6;
constexpr int kBitRates[] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160,
                             192, 224, 256, 320, 384, 448, 512, 576, 640};

std::uint32_t read_bits(const std::uint8_t* data, std::size_t start, std::size_t count) {
    std::uint32_t value = 0;
    for (std::size_t index = start; index < start + count; ++index) {
        const std::uint32_t bit = (data[index >> 3] >> (7u - (index & 7u))) & 1u;
        value = (value << 1) | bit;
    }
    return value;
}

}  // namespace

bool parse_syncframe_header(const std::uint8_t* data, std::size_t size, std::size_t offset,
                            Frame* out) {
    if (data == nullptr || offset > size || size - offset < kHeaderBytes) {
        return false;
    }
    if (static_cast<std::uint16_t>((static_cast<std::uint16_t>(data[offset]) << 8) |
                                   data[offset + 1]) != FrameReader::kSyncword) {
        return false;
    }
    Frame frame;
    frame.data = data + offset;
    frame.offset = offset;
    data += offset;
    size -= offset;
    const std::uint32_t bsid = read_bits(data, 40u, 5u);
    frame.bsid = static_cast<std::uint8_t>(bsid);

    if (bsid <= 8u) {
        frame.codec = 0;
        const std::uint32_t fscod = read_bits(data, 32u, 2u);
        const std::uint32_t frmsizecod = read_bits(data, 34u, 6u);
        if (fscod > 2u || frmsizecod >= 38u) {
            return false;
        }
        const int rate = kBitRates[frmsizecod / 2];
        const int words = fscod == 0 ? rate * 2 : fscod == 2 ? rate * 3
            : rate * 320 / 147 + static_cast<int>(frmsizecod % 2);
        frame.size = static_cast<std::size_t>(words) * 2u;
        if (size < 7) { return false; }
        frame.acmod = static_cast<std::uint8_t>(read_bits(data, 48u, 3u));
        std::size_t bit = 51u;
        if ((frame.acmod & 0x1u) != 0u && frame.acmod != 0x1u) {
            bit += 2u;  // cmixlev
        }
        if ((frame.acmod & 0x4u) != 0u) {
            bit += 2u;  // surmixlev
        }
        if (frame.acmod == 0x2u) {
            bit += 2u;  // dsurmod
        }
        if (bit / 8u >= size) { return false; }
        frame.lfeon = static_cast<std::uint8_t>(read_bits(data, bit, 1u));
        if (out != nullptr) {
            *out = frame;
        }
        return true;
    }

    frame.codec = 1;
    frame.strmtyp = static_cast<std::uint8_t>(read_bits(data, 16u, 2u));
    frame.substreamid = static_cast<std::uint8_t>(read_bits(data, 18u, 3u));
    const std::uint32_t frmsiz = read_bits(data, 21u, 11u);
    frame.size = (static_cast<std::size_t>(frmsiz) + 1u) * 2u;
    // fscod==3 also consumes two bits (fscod2), so acmod always starts at bit 36.
    frame.acmod = static_cast<std::uint8_t>(read_bits(data, 36u, 3u));
    frame.lfeon = static_cast<std::uint8_t>(read_bits(data, 39u, 1u));
    if (frame.size < 8) { return false; }
    if (frame.strmtyp == 1u) {
        // The dependent map may end well beyond the six-byte prefix.
        // A short packet must never borrow bits from the following frame.
        const auto end = std::min(size, frame.size) * 8;
        std::size_t bit = 45;
        for (int program = 0; program < (frame.acmod == 0 ? 2 : 1); ++program) {
            bit += 5;
            if (bit >= end) { return false; }
            if (read_bits(data, bit++, 1)) { bit += 8; }
        }
        if (bit >= end) { return false; }
        if (read_bits(data, bit++, 1)) {
            if (bit + 16 > end) { return false; }
            frame.has_chanmap = 1;
            frame.chanmap = static_cast<std::uint16_t>(read_bits(data, bit, 16));
        }
    }
    if (out != nullptr) {
        *out = frame;
    }
    return true;
}

void FrameReader::push(const std::uint8_t* data, std::size_t size) {
    if (failed_ || data == nullptr || size == 0) {
        return;
    }
    if (consumed_ > 0) {
        compact();
    }
    buffer_.insert(buffer_.end(), data, data + size);
}

void FrameReader::compact() {
    if (consumed_ == 0) {
        return;
    }
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(consumed_));
    base_offset_ += consumed_;
    consumed_ = 0;
}

void FrameReader::fail(dekophony_error code, std::string message) {
    failed_ = true;
    error_ = code;
    message_ = std::move(message);
}

FrameReader::Next FrameReader::next(Frame* out) {
    if (failed_) {
        return Next::Fail;
    }
    const std::size_t available = buffer_.size() - consumed_;
    if (available == 0) {
        return Next::End;
    }
    const std::uint8_t* p = buffer_.data() + consumed_;

    // A frame whose header does not fit is rejected rather than silently
    // resynchronised on the next 0x0B77.
    if (available < kHeaderBytes) {
        if (finished_) {
            fail(DEKOPHONY_ERR_EAC3_SYNCFRAME, "syncframe header truncated at end of input");
            return Next::Fail;
        }
        return Next::End;
    }

    Frame frame;
    if (!parse_syncframe_header(p, available, 0, &frame) || frame.size == 0u) {
        // The longest dependent channel-map header occupies 90 bits.
        if (available < 12 && !finished_) {
            return Next::End;
        }
        fail(DEKOPHONY_ERR_EAC3_SYNCFRAME,
             "invalid syncframe header (silent resynchronisation is not allowed)");
        return Next::Fail;
    }

    if (frame.size > available) {
        if (!finished_) {
            return Next::End;
        }
        fail(DEKOPHONY_ERR_BITSTREAM_TRUNCATED,
             "last syncframe extends past end of input (declared " +
                 std::to_string(frame.size) + " bytes, remaining " +
                 std::to_string(available) + ")");
        return Next::Fail;
    }

    // A dependent id is local to its parent. A second program can also
    // carry dependent 0 without advancing the presentation clock.
    if (frame.strmtyp != 1 && frame.substreamid == 0 && frames_emitted_ != 0) {
        ++audio_frame_index_;
    }
    if (out != nullptr) {
        frame.audio_frame_index = audio_frame_index_;
        frame.data = p;
        frame.offset = base_offset_ + consumed_;
        *out = frame;
    }
    consumed_ += frame.size;
    stream_offset_ = base_offset_ + consumed_;
    ++frames_emitted_;
    return Next::Ok;
}

dekophony_error FrameReader::frame_bytes(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                   std::size_t* out_frame_bytes) {
    if (data == nullptr || out_frame_bytes == nullptr) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    Frame frame;
    if (!parse_syncframe_header(data, size, offset, &frame)) {
        return DEKOPHONY_ERR_EAC3_SYNCFRAME;
    }
    if (frame.size > size - offset) {
        return DEKOPHONY_ERR_BITSTREAM_TRUNCATED;
    }
    *out_frame_bytes = frame.size;
    return DEKOPHONY_OK;
}

}  // namespace dekophony::eac3
