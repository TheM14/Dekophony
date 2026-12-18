#include "wav_pcm.h"
#include "foundation/fs_utf8.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>

namespace dekophony::io {

namespace {

std::uint16_t read_u16(const std::uint8_t* data) {
    return static_cast<std::uint16_t>(data[0] | (data[1] << 8));
}

std::uint32_t read_u32(const std::uint8_t* data) {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

std::string fourcc(const std::uint8_t* data) {
    return std::string(reinterpret_cast<const char*>(data), 4);
}

float sample_to_float(const std::uint8_t* data, std::uint16_t format, std::uint16_t bits) {
    if (format == 3u) {
        if (bits == 32u) {
            float value = 0.0f;
            std::memcpy(&value, data, sizeof(value));
            return value;
        }
        double value = 0.0;
        std::memcpy(&value, data, sizeof(value));
        return static_cast<float>(value);
    }
    if (bits == 16u) {
        const std::int16_t value = static_cast<std::int16_t>(read_u16(data));
        return static_cast<float>(value) / 32768.0f;
    }
    if (bits == 24u) {
        std::int32_t value = static_cast<std::int32_t>(data[0]) |
                             (static_cast<std::int32_t>(data[1]) << 8) |
                             (static_cast<std::int32_t>(data[2]) << 16);
        if ((value & 0x00800000) != 0) {
            value |= static_cast<std::int32_t>(0xFF000000u);
        }
        return static_cast<float>(value) / 8388608.0f;
    }
    if (bits == 32u) {
        const std::int32_t value = static_cast<std::int32_t>(read_u32(data));
        return static_cast<float>(static_cast<double>(value) / 2147483648.0);
    }
    return 0.0f;
}

Status malformed(const std::string& message) {
    return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, stage::kFoundation, message);
}

}  // namespace

void PcmReader::open_f32le(std::uint16_t channels) {
    format_ = 3;
    bits_ = 32;
    rate_ = 48000;
    channels_ = channels;
    align_ = static_cast<std::uint16_t>(channels * sizeof(float));
    remaining_.reset();
}

Status PcmReader::open_wav(bool pipe) {
    std::array<std::uint8_t, 40> header{};
    auto read = [&](std::uint32_t bytes) {
        return static_cast<bool>(input_.read(reinterpret_cast<char*>(header.data()), bytes));
    };
    if (!read(12) || fourcc(header.data() + 8) != "WAVE") { return malformed("invalid WAV header"); }
    const auto type = fourcc(header.data());
    const bool wide = type == "RF64" || type == "BW64";
    if (!wide && type != "RIFF") { return malformed("expected RIFF, RF64 or BW64"); }

    std::optional<std::uint64_t> data64;
    bool have_format = false;
    while (read(8)) {
        const auto id = fourcc(header.data());
        const std::uint32_t size = read_u32(header.data() + 4);
        std::uint32_t used = 0;
        if (id == "data") {
            if (!have_format) { return malformed("WAV data precedes fmt"); }
            if (size == 0xffffffffu) {
                remaining_ = data64;
                if (!remaining_ && !pipe) { return malformed("missing WAV data size"); }
            } else {
                remaining_ = size;
            }
            if (remaining_ && (!*remaining_ || *remaining_ % align_)) {
                return malformed("empty or misaligned WAV data");
            }
            return Status::success();
        }
        if (id == "ds64" && wide) {
            used = 28;
            if (size < used || !read(used)) { return malformed("truncated ds64 chunk"); }
            const auto n = read_u32(header.data() + 8) |
                           (static_cast<std::uint64_t>(read_u32(header.data() + 12)) << 32);
            if (n && n != std::numeric_limits<std::uint64_t>::max()) { data64 = n; }
        } else if (id == "fmt ") {
            used = std::min(size, 40u);
            if (have_format || used < 16 || !read(used)) { return malformed("invalid WAV fmt chunk"); }
            format_ = read_u16(header.data());
            channels_ = read_u16(header.data() + 2);
            rate_ = read_u32(header.data() + 4);
            align_ = read_u16(header.data() + 12);
            bits_ = read_u16(header.data() + 14);
            if (format_ == 0xfffe) {
                constexpr std::uint8_t guid_tail[] = {
                    0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
                if (used < 40 || read_u16(header.data() + 16) < 22 ||
                    std::memcmp(header.data() + 26, guid_tail, sizeof(guid_tail))) {
                    return malformed("invalid WAVEFORMATEXTENSIBLE subformat");
                }
                format_ = read_u16(header.data() + 24);
            }
            const bool integer = format_ == 1 && (bits_ == 16 || bits_ == 24 || bits_ == 32);
            const bool floating = format_ == 3 && (bits_ == 32 || bits_ == 64);
            if (!integer && !floating) { return malformed("unsupported WAV sample format or bit depth"); }
            if (!channels_ || !rate_ || align_ != channels_ * (bits_ / 8u)) {
                return malformed("invalid WAV channel count, sample rate or block alignment");
            }
            have_format = true;
        }
        // Skip metadata and the RIFF word-alignment byte without seeking.
        const auto skip = static_cast<std::streamsize>(size - used) + (size & 1u);
        if (skip && input_.ignore(skip).gcount() != skip) { return malformed("truncated WAV chunk: " + id); }
    }
    return malformed("missing WAV data chunk");
}

Status PcmReader::read(std::size_t frames, std::vector<float>& block) {
    block.clear();
    if (!align_) { return malformed("PCM reader not configured"); }
    if (frames > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()) / align_) {
        return malformed("PCM read request is too large");
    }
    auto count = frames * align_;
    if (remaining_) { count = static_cast<std::size_t>(std::min<std::uint64_t>(count, *remaining_)); }
    if (!count) { return Status::success(); }
    const bool direct = format_ == 3 && bits_ == 32;
    if (direct) { block.resize(count / sizeof(float)); }
    else { bytes_.resize(count); }
    auto* dest = direct ? reinterpret_cast<char*>(block.data()) : reinterpret_cast<char*>(bytes_.data());
    input_.read(dest, static_cast<std::streamsize>(count));
    const auto got = static_cast<std::size_t>(input_.gcount());
    if (input_.bad() || (!input_ && !input_.eof())) {
        return Status::fail(DEKOPHONY_ERR_IO, stage::kFoundation, "cannot read PCM input");
    }
    if (remaining_ && got != count) { return malformed("truncated WAV data"); }
    if (got % align_) { return malformed("incomplete interleaved PCM sample frame"); }
    if (remaining_) { *remaining_ -= got; }
    const auto width = bits_ / 8u;
    block.resize(got / width);
    if (!direct) {
        for (std::size_t i = 0; i < block.size(); ++i) {
            block[i] = sample_to_float(bytes_.data() + i * width, format_, bits_);
        }
    }
    return Status::success();
}

Status read_wav_file(const std::string& path, WavAudio* out) {
    if (!out) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kFoundation, "WAV output pointer is null");
    }
    auto stream = fs_utf8::open_input(path);
    if (!stream) {
        return Status::fail(DEKOPHONY_ERR_IO, stage::kFoundation, "cannot open WAV file: " + path);
    }
    PcmReader reader(stream);
    auto status = reader.open_wav(false);
    if (!status.ok()) { return status; }
    out->sample_rate = reader.rate();
    out->channels = reader.channels();
    out->samples.clear();
    std::vector<float> block;
    do {
        status = reader.read(4096, block);
        if (!status.ok()) { return status; }
        out->samples.insert(out->samples.end(), block.begin(), block.end());
    } while (!block.empty());
    return Status::success();
}

}  // namespace dekophony::io
