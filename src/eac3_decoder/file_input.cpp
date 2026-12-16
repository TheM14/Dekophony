#include "eac3_decoder/file_input.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <utility>

#include "foundation/fs_utf8.h"
#include "foundation/stages.h"
#include "process.h"

namespace joc::decoder {
namespace {

namespace fs = std::filesystem;
static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);

std::string reference(const std::string& explicit_path) {
    if (!explicit_path.empty()) { return explicit_path; }
    const char* env = std::getenv("FFMPEG");
    return env && *env ? env : "ffmpeg";
}

Status check_executable(const std::string& executable) {
    const auto name = reference(executable);
    if (!fs_utf8::find_executable(name).empty()) { return Status::success(); }
    return Status::fail(JOC_ERR_LIBRARY_MISSING, "ffmpeg_path",
                        "ffmpeg not found: '" + name +
                        "'; pass --ffmpeg PATH or set the FFMPEG environment variable");
}

// Own only a directory we created exclusively. Never reuse a stale file.
Status create_directory(const std::string& work_dir, std::string& result) {
    const auto base = fs_utf8::to_path(work_dir.empty() ? fs_utf8::temp_directory() : work_dir);
    std::error_code ec;
    fs::create_directories(base, ec);
    if (!ec) {
        std::random_device random;
        for (int attempt = 0; attempt < 8; ++attempt) {
            auto dir = base / ("joc_input_" + std::to_string(random()));
            if (fs::create_directory(dir, ec)) {
                result = fs_utf8::from_path(dir);
                return Status::success();
            }
            if (ec) { break; }
        }
    }
    return Status::fail(JOC_ERR_OUTPUT_OPEN, "work_dir",
                        "cannot create a private temporary directory in " + fs_utf8::from_path(base));
}

void cleanup(std::string& directory, const char* name) {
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
        return Status::fail(JOC_ERR_INVALID_ARGUMENT, "decode", "invalid core PCM request");
    }
    return Status::success();
}

// Shared file transport for the placeholder and the pre-decoded PCM source.
class PcmReader final : public Decoder {
public:
    explicit PcmReader(std::string path = {}) : path_(std::move(path)) {}

    Status open(const DecodeRequest& request) override {
        close();
        const Status valid = validate_request(request);
        if (!valid.ok()) { return valid; }
        return open_file(path_, request);
    }

    Status open_file(const std::string& path, const DecodeRequest& request, bool decoded = false) {
        const auto bytes = audio::channels(request.layout) * audio::kFrameSamples * sizeof(float);
        std::error_code ec;
        const auto length = fs_utf8::file_size(path, ec);
        if (ec) {
            return Status::fail(JOC_ERR_INPUT_NOT_FOUND, "bed_path", "cannot read PCM: " + path);
        }
        const auto wanted = request.frame_limit ? std::min(request.frame_limit, request.frame_count)
                                                : request.frame_count;
        // A caller using --bed with --duration may have supplied only the prefix.
        // The decoder itself must always have produced a complete stream.
        const auto available = length / bytes;
        if (length % bytes || available < wanted || available > request.frame_count ||
            (decoded && available != request.frame_count)) {
            return Status::fail(JOC_ERR_INPUT_FORMAT, "bed_path",
                                "core PCM length does not match " +
                                std::to_string(request.frame_count) + " frames of " +
                                std::to_string(audio::channels(request.layout)) + " channels");
        }
        file_ = fs_utf8::open_input(path);
        if (!file_) {
            return Status::fail(JOC_ERR_INPUT_NOT_FOUND, "bed_path", "cannot open PCM: " + path);
        }
        frames_ = wanted;
        layout_ = request.layout;
        return Status::success();
    }

    Status read(audio::CorePcmFrame& frame, bool& eof) override {
        eof = false;
        if (!file_.is_open()) {
            return Status::fail(JOC_ERR_STATE, "decode", "no open core PCM session");
        }
        if (index_ == frames_) {
            eof = true;
            return Status::success();
        }
        frame.interleaved.resize(audio::channels(layout_) * audio::kFrameSamples);
        const auto bytes = static_cast<std::streamsize>(frame.interleaved.size() * sizeof(float));
        if (!file_.read(reinterpret_cast<char*>(frame.interleaved.data()), bytes)) {
            close();
            return Status::fail(JOC_ERR_INPUT_FORMAT, "decode", "incomplete core PCM frame");
        }
        frame.layout = layout_;
        frame.sample_rate = audio::kSampleRate;
        frame.pts_samples = index_++ * audio::kFrameSamples;
        return Status::success();
    }

    void close() override {
        if (file_.is_open()) { file_.close(); }
        index_ = frames_ = 0;
    }

private:
    std::ifstream file_;
    std::string path_;
    std::uint64_t index_ = 0, frames_ = 0;
    audio::CoreLayout layout_ = audio::CoreLayout::Unknown;
};

class FfmpegDecoder final : public Decoder {
public:
    FfmpegDecoder(std::string executable, std::string work_dir)
        : executable_(std::move(executable)), work_dir_(std::move(work_dir)) {}
    ~FfmpegDecoder() override { close(); }
    Status check() const override { return check_executable(executable_); }

    Status open(const DecodeRequest& request) override {
        close();
        Status status = validate_request(request);
        if (!status.ok()) { return status; }
        if (request.elementary_path.empty() || !fs_utf8::exists(request.elementary_path)) {
            return Status::fail(JOC_ERR_INPUT_NOT_FOUND, "input", "missing elementary stream");
        }
        status = check();
        if (!status.ok()) { return status; }
        status = create_directory(work_dir_, temp_dir_);
        if (!status.ok()) { return status; }
        const auto path = fs_utf8::from_path(fs_utf8::to_path(temp_dir_) / "core_f32le.raw");
        std::vector<std::string> args = {fs_utf8::find_executable(reference(executable_)),
                                         "-hide_banner", "-loglevel", "error"};
        if (request.target_level != 0) {
            args.insert(args.end(), {"-target_level", std::to_string(request.target_level)});
        }
        char drc[64];
        std::snprintf(drc, sizeof(drc), "%.10g", request.dynamic_range_scale);
        args.insert(args.end(), {"-drc_scale", drc, "-y", "-i", request.elementary_path,
                                 "-map", "0:a:0", "-vn"});
        // Forcing eight channels would turn height pairs into rear surrounds.
        if (request.layout == audio::CoreLayout::Surround51) {
            args.insert(args.end(), {"-ac", "6"});
        }
        args.insert(args.end(), {"-ar", "48000", "-c:a", "pcm_f32le", "-f", "f32le", path});
        ProcessResult result;
        status = run_process(args, &result);
        if (status.ok()) {
            status = reader_.open_file(path, request, true);
        } else {
            status = Status::fail(status.code(), "decode", status.message());
        }
        if (!status.ok()) { close(); }
        return status;
    }

    Status read(audio::CorePcmFrame& frame, bool& eof) override { return reader_.read(frame, eof); }
    void close() override {
        reader_.close();
        cleanup(temp_dir_, "core_f32le.raw");
    }

private:
    std::string executable_, work_dir_, temp_dir_;
    PcmReader reader_;
};

}  // namespace

std::unique_ptr<Decoder> make_ffmpeg_decoder(std::string executable, std::string work_dir) {
    return std::make_unique<FfmpegDecoder>(std::move(executable), std::move(work_dir));
}

std::unique_ptr<Decoder> make_default_decoder() {
    return make_ffmpeg_decoder({}, {});
}

std::unique_ptr<Decoder> make_pcm_reader(std::string path) {
    return std::make_unique<PcmReader>(std::move(path));
}

SyncframeFile::SyncframeFile(const std::string& path)
    : input_(fs_utf8::open_input(path)), chunk_(1u << 20) {
    if (!input_) {
        status_ = Status::fail(JOC_ERR_INPUT_NOT_FOUND, stage::kEac3,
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

ElementaryFile::ElementaryFile(const char* path, const char* executable, const char* work_dir)
    : input_(path ? path : ""), path_(input_), executable_(executable ? executable : ""),
      work_dir_(work_dir ? work_dir : "") {
    auto ext = fs_utf8::from_path(fs_utf8::to_path(input_).extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); }
    }
    elementary_ = ext == ".ec3" || ext == ".eac3";
}

ElementaryFile::~ElementaryFile() { cleanup(temp_dir_, "input.eac3"); }

Status ElementaryFile::check() const {
    return elementary_ ? Status::success() : check_executable(executable_);
}

Status ElementaryFile::prepare() {
    if (elementary_) { return Status::success(); }
    auto status = check();
    if (!status.ok()) { return status; }
    status = create_directory(work_dir_, temp_dir_);
    if (!status.ok()) { return status; }
    path_ = fs_utf8::from_path(fs_utf8::to_path(temp_dir_) / "input.eac3");
    ProcessResult result;
    status = run_process({fs_utf8::find_executable(reference(executable_)),
                              "-hide_banner", "-loglevel", "error", "-y", "-i", input_,
                              "-map", "0:a:0", "-vn", "-c:a", "copy", "-f", "eac3", path_},
                             &result);
    if (!status.ok()) { return Status::fail(status.code(), "input", status.message()); }
    return Status::success();
}

}  // namespace joc::decoder
