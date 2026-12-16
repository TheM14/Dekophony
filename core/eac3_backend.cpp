#include "eac3_backend.h"

#include "foundation/module_client.h"

namespace dekophony::eac3_backend {
namespace {

Status result(std::int32_t code) { return module_status(code, dekophony_eac3_last_error); }

template<class Factory>
Status create_session(Factory factory) {
    if (dekophony_eac3_abi_version() != DEKOPHONY_EAC3_ABI_VERSION) {
        return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "decoder", "E-AC-3 ABI version mismatch");
    }
    return result(factory());
}

class Session final : public decoder::Decoder {
public:
    explicit Session(const char* path)
        : created_(create_session([&] { return dekophony_eac3_create_pcm(path, &impl_); })) {}
    Session(const char* exe, const char* dir)
        : created_(create_session([&] { return dekophony_eac3_create_ffmpeg(exe, dir, &impl_); })) {}
    ~Session() override { dekophony_eac3_destroy(impl_); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    Status check() const override {
        return created_.ok() ? result(dekophony_eac3_check(impl_)) : created_;
    }
    Status open(const decoder::DecodeRequest& request) override {
        if (!created_.ok()) { return created_; }
        return result(dekophony_eac3_open(impl_, request.elementary_path.c_str(),
            static_cast<std::uint32_t>(request.layout), request.frame_count, request.dynamic_range_scale,
            request.target_level, request.frame_limit));
    }
    Status read_view(audio::CorePcmFrame&, audio::CorePcmView& frame, bool& eof) override {
        dekophony_core_pcm_frame pcm{};
        std::uint32_t end = 0;
        auto status = result(dekophony_eac3_read(impl_, &pcm, &end));
        eof = end != 0;
        frame = audio::borrow_pcm(pcm);
        if (status.ok() && !eof && !frame.valid()) {
            return Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "decoder", "invalid core PCM frame");
        }
        return status;
    }
    Status read(audio::CorePcmFrame& storage, bool& eof) override {
        audio::CorePcmView view;
        auto status = read_view(storage, view, eof);
        if (status.ok() && !eof) {
            storage.layout = view.layout;
            storage.sample_rate = view.sample_rate;
            storage.pts_samples = view.pts_samples;
            storage.interleaved.assign(view.interleaved.begin(), view.interleaved.end());
        }
        return status;
    }
    void close() override { dekophony_eac3_close(impl_); }

private:
    dekophony_eac3_decoder* impl_ = nullptr;
    Status created_;
};

}  // namespace

std::unique_ptr<decoder::Decoder> make_pcm_reader(const char* path) {
    return std::make_unique<Session>(path);
}

std::unique_ptr<decoder::Decoder> make_ffmpeg_decoder(const char* executable, const char* work_dir) {
    return std::make_unique<Session>(executable, work_dir);
}

ElementaryFile::ElementaryFile(const char* path, const char* executable, const char* work_dir)
    : created_(create_session([&] { return dekophony_eac3_input_create(path, executable, work_dir, &input_); })) {}

Status ElementaryFile::check() const {
    return created_.ok() ? result(dekophony_eac3_input_check(input_)) : created_;
}

Status ElementaryFile::prepare(std::string& path, std::uint64_t& frames) {
    if (!created_.ok()) { return created_; }
    const char* prepared = nullptr;
    auto status = result(dekophony_eac3_input_prepare(input_, &prepared, &frames));
    if (status.ok()) { path = prepared; }
    return status;
}

SyncframeFile::SyncframeFile(const std::string& path)
    : status_(create_session([&] { return dekophony_eac3_scan_create(path.c_str(), &scan_); })) {}

bool SyncframeFile::next(Syncframe& frame) {
    if (!status_.ok()) { return false; }
    status_ = result(dekophony_eac3_scan_next(scan_, &frame.data, &frame.size, &frame.audio_frame_index));
    return status_.ok() && frame.data;
}

}  // namespace dekophony::eac3_backend
