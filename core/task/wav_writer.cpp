#include "wav_writer.h"
#include "foundation/pcm24.h"
#include "foundation/fs_utf8.h"
#include "event_bus.h"

#include <cctype>
#include <cstring>
#include <filesystem>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace dekophony::io {

namespace {

bool stdin_is_interactive() {
#ifdef _WIN32
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

constexpr std::uint16_t kWaveFormatPcm = 0x0001;
constexpr std::uint16_t kWaveFormatIeeeFloat = 0x0003;
constexpr std::uint16_t kWaveFormatExtensible = 0xFFFE;
constexpr std::uint8_t kPcmGuid[16] = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                  0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
constexpr std::uint8_t kFloatGuid[16] = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

void put_u16(std::string* out, std::uint16_t value) {
    char buffer[2];
    std::memcpy(buffer, &value, 2);
    out->append(buffer, 2);
}

void put_u32(std::string* out, std::uint32_t value) {
    char buffer[4];
    std::memcpy(buffer, &value, 4);
    out->append(buffer, 4);
}

void put_u64(std::string* out, std::uint64_t value) {
    char buffer[8];
    std::memcpy(buffer, &value, 8);
    out->append(buffer, 8);
}

// Port of speaker_wav._fmt_chunk.
std::string fmt_chunk(std::uint32_t channels, std::uint32_t rate, SampleFormat format, WavInfo* info) {
    std::uint16_t simple_tag = 0;
    const std::uint8_t* guid = nullptr;
    if (format == SampleFormat::Float32) {
        info->bits_per_sample = 32;
        info->bytes_per_sample = 4;
        simple_tag = kWaveFormatIeeeFloat;
        guid = kFloatGuid;
    } else {
        info->bits_per_sample = 24;
        info->bytes_per_sample = 3;
        simple_tag = kWaveFormatPcm;
        guid = kPcmGuid;
    }
    const std::uint32_t block_align = channels * info->bytes_per_sample;
    const std::uint32_t byte_rate = rate * block_align;
    info->block_align = block_align;

    std::string body;
    if (channels <= 2) {
        put_u16(&body, simple_tag);
        put_u16(&body, static_cast<std::uint16_t>(channels));
        put_u32(&body, rate);
        put_u32(&body, byte_rate);
        put_u16(&body, static_cast<std::uint16_t>(block_align));
        put_u16(&body, static_cast<std::uint16_t>(info->bits_per_sample));
    } else {
        put_u16(&body, kWaveFormatExtensible);
        put_u16(&body, static_cast<std::uint16_t>(channels));
        put_u32(&body, rate);
        put_u32(&body, byte_rate);
        put_u16(&body, static_cast<std::uint16_t>(block_align));
        put_u16(&body, static_cast<std::uint16_t>(info->bits_per_sample));
        put_u16(&body, 22);
        put_u16(&body, static_cast<std::uint16_t>(info->bits_per_sample));
        put_u32(&body, 0);
        body.append(reinterpret_cast<const char*>(guid), 16);
    }
    return body;
}

}  // namespace

Status select_wav_format(std::uint32_t requested, std::uint32_t action, double peak,
                         std::uint64_t over_unity_frames, std::uint32_t* actual,
                         telemetry::EventBus* bus) {
    *actual = requested;
    if (requested != DEKOPHONY_FORMAT_PCM24 || over_unity_frames == 0u) {
        return Status::success();
    }
    char notice[512];
    std::snprintf(notice, sizeof(notice),
                  "[clip] int24 将发生削波：peak=%.9g，至少一个声道超出 [-1,1] 的采样时刻数=%llu",
                  peak, static_cast<unsigned long long>(over_unity_frames));
    std::fprintf(stderr, "%s\n", notice);
    if (bus) { bus->warning(notice); }
    if (action == DEKOPHONY_CLIP_ASK) {
        if (!stdin_is_interactive()) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                                "检测到 int24 削波，但当前不是交互终端；请使用 "
                                "--clip-action continue、--clip-action float32 或 "
                                "--clip-action abort");
        }
        for (;;) {
            std::fputs("继续写 int24 并截断 [i] / 改为 float32 [f，默认] / 取消 [a]：", stderr);
            std::fflush(stderr);
            char line[64] = {0};
            if (std::fgets(line, sizeof(line), stdin) == nullptr) {
                return Status::fail(DEKOPHONY_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                                    "用户因 int24 削波取消输出");
            }
            std::string answer(line);
            while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r' ||
                                       answer.back() == ' ')) {
                answer.pop_back();
            }
            for (char& character : answer) {
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            }
            if (answer.empty() || answer == "f" || answer == "float" || answer == "float32") {
                action = DEKOPHONY_CLIP_FLOAT32;
                break;
            }
            if (answer == "i" || answer == "int" || answer == "int24" || answer == "c" ||
                answer == "continue") {
                action = DEKOPHONY_CLIP_CONTINUE;
                break;
            }
            if (answer == "a" || answer == "abort" || answer == "q" || answer == "quit" ||
                answer == "n" || answer == "no") {
                action = DEKOPHONY_CLIP_ABORT;
                break;
            }
            std::fputs("请输入 i、f 或 a。\n", stderr);
        }
    }
    if (action == DEKOPHONY_CLIP_CONTINUE) {
        std::fputs("[clip] 将继续写 int24，超范围值会截断到 [-1,1]。\n", stdout);
        *actual = DEKOPHONY_FORMAT_PCM24;
        return Status::success();
    }
    if (action == DEKOPHONY_CLIP_FLOAT32) {
        std::fputs("[clip] 已切换为 float32 WAV，不执行截断。\n", stdout);
        *actual = DEKOPHONY_FORMAT_FLOAT32;
        return Status::success();
    }
    if (action == DEKOPHONY_CLIP_ABORT) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_CLIP_ABORT, stage::kOutput,
                            "用户因 int24 削波取消输出");
    }
    return Status::fail(DEKOPHONY_ERR_INVALID_CONFIG, stage::kOutput, "unknown clip action");
}

void pack_int24(const float* interleaved, std::size_t frames, std::size_t channels,
                std::string* out) {
    const std::size_t count = frames * channels;
    out->resize(count * 3);
    char* target = out->data();
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t bits = pcm24_bits(interleaved[i]);
        target[i * 3 + 0] = static_cast<char>(bits & 0xFFu);
        target[i * 3 + 1] = static_cast<char>((bits >> 8) & 0xFFu);
        target[i * 3 + 2] = static_cast<char>((bits >> 16) & 0xFFu);
    }
}

WavWriter::~WavWriter() {
    if (file_ != nullptr) {
        std::fclose(file_);
        file_ = nullptr;
    }
}

Status WavWriter::open(const std::string& path, std::uint32_t channels, std::uint32_t rate,
                       SampleFormat format, std::uint64_t total_frames) {
    if (channels == 0 || rate == 0) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "WAV writer needs a positive channel count and rate");
    }
    path_ = path;
    channels_ = channels;
    total_frames_ = total_frames;
    frames_written_ = 0;
    finalized_ = false;
    info_ = WavInfo{};
    info_.format = format;

    rate_ = rate;
    file_ = fs_utf8::fopen(path, "wb");
    if (file_ == nullptr) {
        // The reference creates the parent directory itself.
        std::error_code ignored;
        const std::filesystem::path parent = fs_utf8::to_path(path).parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ignored);
        }
        file_ = fs_utf8::fopen(path, "wb");
    }
    if (file_ == nullptr) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput, "cannot open " + path);
    }
    return write_header(total_frames == kUnknownFrames ? 0 : total_frames);
}

Status WavWriter::write_header(std::uint64_t total_frames) {
    const std::string fmt = fmt_chunk(channels_, rate_, info_.format, &info_);
    const std::uint64_t data_size = total_frames * info_.block_align;
    info_.data_bytes = data_size;
    const bool reserve = total_frames_ == kUnknownFrames;
    const std::uint64_t riff_file_size = 12u + (reserve ? 36u : 0u) + 8u + fmt.size() + 8u + data_size;
    const bool rf64 = (riff_file_size - 8u) > 0xFFFFFFFFull;
    info_.rf64 = rf64;

    std::string header;
    if (rf64) {
        const std::uint64_t file_size = 12u + 36u + 8u + fmt.size() + 8u + data_size;
        header.append("RF64", 4);
        put_u32(&header, 0xFFFFFFFFu);
        header.append("WAVE", 4);
        header.append("ds64", 4);
        put_u32(&header, 28);
        put_u64(&header, file_size - 8u);
        put_u64(&header, data_size);
        put_u64(&header, total_frames);
        put_u32(&header, 0);
    } else {
        header.append("RIFF", 4);
        put_u32(&header, static_cast<std::uint32_t>(riff_file_size - 8u));
        header.append("WAVE", 4);
        if (reserve) {
            header.append("JUNK", 4);
            put_u32(&header, 28);
            header.append(28, '\0');
        }
    }
    header.append("fmt ", 4);
    put_u32(&header, static_cast<std::uint32_t>(fmt.size()));
    header.append(fmt);
    header.append("data", 4);
    put_u32(&header, rf64 ? 0xFFFFFFFFu : static_cast<std::uint32_t>(data_size));

    if (std::fwrite(header.data(), 1, header.size(), file_) != header.size()) {
        std::fclose(file_);
        file_ = nullptr;
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write header to " + path_);
    }
    return Status::success();
}

Status WavWriter::write(const float* interleaved, std::size_t frames) {
    if (file_ == nullptr) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "WAV writer is not open");
    }
    if (frames == 0) {
        return Status::success();
    }
    if (frames > total_frames_ - frames_written_) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput,
                            "WAV writer received more frames than the header declared (declared " +
                                std::to_string(total_frames_) + ", written " +
                                std::to_string(frames_written_) + ", requested " +
                                std::to_string(frames) + ")");
    }
    const std::size_t count = frames * channels_;
    if (info_.format == SampleFormat::Float32) {
        if (std::fwrite(interleaved, sizeof(float), count, file_) != count) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "write failed for " + path_);
        }
    } else {
        std::string packed;
        pack_int24(interleaved, frames, channels_, &packed);
        if (std::fwrite(packed.data(), 1, packed.size(), file_) != packed.size()) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "write failed for " + path_);
        }
    }
    frames_written_ += frames;
    return Status::success();
}

Status WavWriter::finalize() {
    if (file_ == nullptr) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "WAV writer is not open");
    }
    if (total_frames_ == kUnknownFrames) {
        if (std::fseek(file_, 0, SEEK_SET) != 0) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot rewind " + path_);
        }
        const auto status = write_header(frames_written_);
        if (!status.ok()) { return status; }
    } else if (frames_written_ != total_frames_) {
        std::fclose(file_);
        file_ = nullptr;
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput,
                            "WAV writer wrote " + std::to_string(frames_written_) + " of " +
                                std::to_string(total_frames_) + " frames");
    }
    const int result = std::fclose(file_);
    file_ = nullptr;
    finalized_ = true;
    if (result != 0) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "close failed for " + path_);
    }
    return Status::success();
}

}  // namespace dekophony::io
