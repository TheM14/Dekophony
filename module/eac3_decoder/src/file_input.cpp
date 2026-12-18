#include "dekophony/eac3_file_input.h"
#include "dekophony/eac3_raw.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <utility>

#include "foundation/fs_utf8.h"
#include "foundation/stages.h"
#include "demux_internal.h"

namespace dekophony::decoder {
namespace {

namespace fs = std::filesystem;
static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);

// Own only a directory we created exclusively. Never reuse a stale file.
Status create_private_directory(const std::string& work_dir, std::string& result) {
    const auto base = fs_utf8::to_path(work_dir.empty() ? fs_utf8::temp_directory() : work_dir);
    std::error_code ec;
    fs::create_directories(base, ec);
    if (!ec) {
        std::random_device random;
        for (int attempt = 0; attempt < 8; ++attempt) {
            auto dir = base / ("dekophony_input_" + std::to_string(random()));
            if (fs::create_directory(dir, ec)) {
                result = fs_utf8::from_path(dir);
                return Status::success();
            }
            if (ec) { break; }
        }
    }
    return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, "work_dir",
                        "cannot create a private temporary directory in " + fs_utf8::from_path(base));
}

void remove_temporary_input(std::string& directory, const char* name) {
    if (directory.empty()) { return; }
    const auto dir = fs_utf8::to_path(directory);
    std::error_code ignored;
    fs::remove(dir / name, ignored);
    fs::remove(dir, ignored);
    directory.clear();
}

Status validate_request(const DecodeRequest& request) {
    if (!audio::channels(request.layout) || !request.frame_count ||
        !std::isfinite(request.dynamic_range_scale)) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "decode", "invalid core PCM request");
    }
    return Status::success();
}

// Explicit external PCM input only.
class CorePcmFileReader final : public Decoder {
public:
    explicit CorePcmFileReader(std::string path) : path_(std::move(path)) {}

    Status open(const DecodeRequest& request) override {
        close();
        const Status valid = validate_request(request);
        if (!valid.ok()) { return valid; }
        const auto& path = path_;
        const auto frame_bytes = audio::channels(request.layout) * audio::kFrameSamples * sizeof(float);
        std::error_code ec;
        const auto file_bytes = fs_utf8::file_size(path, ec);
        if (ec) {
            return Status::fail(DEKOPHONY_ERR_INPUT_NOT_FOUND, "bed_path", "cannot read PCM: " + path);
        }
        const auto requested_frames = request.frame_limit
            ? std::min(request.frame_limit, request.frame_count)
            : request.frame_count;
        // A caller using --bed with --duration may have supplied only the prefix.
        const auto available_frames = file_bytes / frame_bytes;
        if (file_bytes % frame_bytes || available_frames < requested_frames ||
            available_frames > request.frame_count) {
            return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "bed_path",
                                "core PCM length does not match " +
                                std::to_string(request.frame_count) + " frames of " +
                                std::to_string(audio::channels(request.layout)) + " channels");
        }
        file_ = fs_utf8::open_input(path);
        if (!file_) {
            return Status::fail(DEKOPHONY_ERR_INPUT_NOT_FOUND, "bed_path", "cannot open PCM: " + path);
        }
        frames_to_read_ = requested_frames;
        layout_ = request.layout;
        return Status::success();
    }

    Status read(audio::CorePcmFrame& frame, bool& eof) override {
        eof = false;
        if (!file_.is_open()) {
            return Status::fail(DEKOPHONY_ERR_STATE, "decode", "no open core PCM session");
        }
        if (frame_index_ == frames_to_read_) {
            eof = true;
            return Status::success();
        }
        frame.interleaved.resize(audio::channels(layout_) * audio::kFrameSamples);
        const auto frame_bytes = static_cast<std::streamsize>(frame.interleaved.size() * sizeof(float));
        if (!file_.read(reinterpret_cast<char*>(frame.interleaved.data()), frame_bytes)) {
            close();
            return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "decode", "incomplete core PCM frame");
        }
        frame.layout = layout_;
        frame.sample_rate = audio::kSampleRate;
        frame.pts_samples = frame_index_++ * audio::kFrameSamples;
        return Status::success();
    }

    void close() override {
        if (file_.is_open()) { file_.close(); }
        frame_index_ = frames_to_read_ = 0;
    }

private:
    std::ifstream file_;
    std::string path_;
    std::uint64_t frame_index_ = 0, frames_to_read_ = 0;
    audio::CoreLayout layout_ = audio::CoreLayout::Unknown;
};

// The fixed JOC carrier is a consumer of the variable-rate elementary
// decoder. Never infer channel identity from the number of samples.
bool matches(audio::CoreLayout layout, const std::vector<eac3::Speaker>& positions) {
    using S = eac3::Speaker;
    using L = audio::CoreLayout;
    static const std::vector<S> surround{S::L,S::R,S::C,S::LFE,S::Ls,S::Rs};
    static const std::vector<S> rear{S::L,S::R,S::C,S::LFE,S::Lrs,S::Rrs,S::Ls,S::Rs};
    static const std::vector<S> height{S::L,S::R,S::C,S::LFE,S::Ls,S::Rs,S::Vhl,S::Vhr};
    static const std::vector<S> top{S::L,S::R,S::C,S::LFE,S::Ls,S::Rs,S::Lts,S::Rts};
    switch (layout) {
    case L::Surround51: return positions == surround;
    case L::Rear71: return positions == rear;
    case L::Height512: return positions == height;
    case L::Top512: return positions == top;
    default: return false;
    }
}

class NativeDecoder final : public Decoder {
public:
    Status open(const DecodeRequest& request) override {
        close();
        auto status = validate_request(request);
        if (!status.ok()) { return status; }
        file_ = fs_utf8::open_input(request.elementary_path);
        if (!file_) {
            return Status::fail(DEKOPHONY_ERR_INPUT_NOT_FOUND, "input",
                                "cannot open elementary stream: " + request.elementary_path);
        }
        eac3::RawOptions options;
        options.core_only = request.layout == audio::CoreLayout::Surround51;
        options.target_level = request.target_level;
        options.drc_scale = request.dynamic_range_scale;
        decoder_ = std::make_unique<eac3::RawDecoder>(options);
        request_ = request;
        limit_ = request.frame_limit ? std::min(request.frame_count, request.frame_limit) : request.frame_count;
        // Prime just the first slice to diagnose layout errors at open().
        status = fetch(false);
        if (!status.ok()) { close(); }
        return status;
    }

    Status read(audio::CorePcmFrame& frame, bool& eof) override {
        eof = false;
        if (!decoder_) { return Status::fail(DEKOPHONY_ERR_STATE, "decode", "no open decoder session"); }
        if (index_ == limit_) {
            eof = true;
            return Status::success();
        }
        if (index_) {
            auto status = fetch(false);
            if (!status.ok()) { close(); return status; }
        }
        frame.layout = request_.layout;
        frame.sample_rate = audio::kSampleRate;
        frame.pts_samples = index_ * audio::kFrameSamples;
        frame.interleaved.resize(pcm_.interleaved.size());
        std::transform(pcm_.interleaved.begin(), pcm_.interleaved.end(), frame.interleaved.begin(),
                       [](double value) { return static_cast<float>(value); });
        if (++index_ == request_.frame_count) {
            auto status = fetch(true);
            if (!status.ok()) { frame = {}; close(); return status; }
        }
        return Status::success();
    }

    void close() override {
        decoder_.reset();
        if (file_.is_open()) { file_.close(); }
        pcm_ = {};
        index_ = 0;
    }

private:
    Status fetch(bool expect_end) {
        using Result = eac3::RawDecoder::Result;
        while (true) {
            const auto result = decoder_->next(pcm_);
            if (result == Result::Error) { return decoder_->status(); }
            if (result == Result::NeedInput) {
                file_.read(reinterpret_cast<char*>(buffer_.data()), buffer_.size());
                if (file_.bad() || (!file_ && !file_.eof())) {
                    return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "decode", "elementary stream read failed");
                }
                decoder_->push({buffer_.data(), static_cast<std::size_t>(file_.gcount())});
                if (file_.eof()) { decoder_->finish(); }
                continue;
            }
            if ((result == Result::End) != expect_end) {
                return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "decode", "elementary frame count mismatch");
            }
            if (expect_end) { return Status::success(); }
            if (pcm_.sample_rate != audio::kSampleRate || pcm_.samples != audio::kFrameSamples ||
                pcm_.pts_samples != static_cast<std::int64_t>(index_ * audio::kFrameSamples) ||
                !matches(request_.layout, pcm_.speakers)) {
                return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "decode",
                                    "expected a 48 kHz six-block frame in the requested carrier layout");
            }
            return Status::success();
        }
    }

    std::ifstream file_;
    std::array<std::uint8_t, 16384> buffer_{};
    DecodeRequest request_;
    std::unique_ptr<eac3::RawDecoder> decoder_;
    eac3::RawPcm pcm_;
    std::uint64_t index_ = 0, limit_ = 0;
};

}  // namespace

std::unique_ptr<Decoder> make_default_decoder() {
    return std::make_unique<NativeDecoder>();
}

// Retain the old factory signature for source and binary compatibility.
std::unique_ptr<Decoder> make_ffmpeg_decoder(std::string, std::string) {
    return make_default_decoder();
}

std::unique_ptr<Decoder> make_pcm_reader(std::string path) {
    return std::make_unique<CorePcmFileReader>(std::move(path));
}

SyncframeFile::SyncframeFile(const std::string& path)
    : input_(fs_utf8::open_input(path)), chunk_(1u << 20) {
    if (!input_) {
        status_ = Status::fail(DEKOPHONY_ERR_INPUT_NOT_FOUND, stage::kEac3,
                               "cannot open the E-AC-3 stream: " + path);
    }
}

bool SyncframeFile::next(eac3::Frame& frame) {
    while (status_.ok()) {
        const auto state = reader_.next(&frame);
        if (state == eac3::FrameReader::Next::Ok) { return true; }
        if (state == eac3::FrameReader::Next::Fail) {
            status_ = Status::fail(reader_.error(), stage::kEac3, reader_.error_message());
            return false;
        }
        if (finished_) { return false; }
        input_.read(reinterpret_cast<char*>(chunk_.data()), static_cast<std::streamsize>(chunk_.size()));
        const auto count = input_.gcount();
        if (count > 0) {
            reader_.push(chunk_.data(), static_cast<std::size_t>(count));
        } else {
            reader_.finish();
            finished_ = true;
        }
    }
    return false;
}

std::uint64_t count_audio_frames(const std::string& path) {
    SyncframeFile input(path);
    eac3::Frame frame;
    std::uint64_t count = 0;
    while (input.next(frame)) { count = frame.audio_frame_index + 1; }
    return count;
}

ElementaryFile::ElementaryFile(const char* path, const char*, const char* work_dir,
                               const dekophony_input_selection* selection)
    : input_(path ? path : ""), path_(input_), work_dir_(work_dir ? work_dir : "") {
    if (selection) {
        if (selection->track_id) { options_.track = selection->track_id; }
        if (selection->program_number) { options_.program = selection->program_number; }
        if (selection->language) { options_.language = selection->language; }
        if (selection->init_segment) { options_.init_path = selection->init_segment; }
    }
    eac3::demux::Report report;
    probe_ = eac3::demux::detail::probe(input_, report);
    elementary_ = report.format == eac3::demux::Format::Elementary && !report.swapped;
}

ElementaryFile::~ElementaryFile() { remove_temporary_input(temp_dir_, "input.eac3"); }

Status ElementaryFile::check() const { return probe_; }

Status ElementaryFile::prepare() {
    if (!probe_.ok() || frame_count_) { return probe_; }
    eac3::demux::Report report;
    if (elementary_) {
        auto status = eac3::demux::read_file(input_, options_, report, {});
        if (status.ok()) { frame_count_ = report.audio_frames; }
        return status;
    }
    auto status = create_private_directory(work_dir_, temp_dir_);
    if (!status.ok()) { return status; }
    auto extracted = fs_utf8::from_path(fs_utf8::to_path(temp_dir_) / "input.eac3");
    auto out = fs_utf8::open_output(extracted);
    if (!out) {
        status = Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, "work_dir", "cannot create temporary E-AC-3 file");
    } else {
        status = eac3::demux::read_file(input_, options_, report, [&](eac3::demux::Packet&& packet) {
            out.write(reinterpret_cast<const char*>(packet.payload.data()),
                      static_cast<std::streamsize>(packet.payload.size()));
            return out ? Status::success() : Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, "work_dir",
                                                         "cannot write temporary E-AC-3 file");
        });
        out.close();
        if (!out && status.ok()) {
            status = Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, "work_dir", "cannot finish temporary E-AC-3 file");
        }
    }
    if (!status.ok()) {
        remove_temporary_input(temp_dir_, "input.eac3");
        return status;
    }
    path_ = std::move(extracted);
    frame_count_ = report.audio_frames;
    return Status::success();
}

}  // namespace dekophony::decoder
