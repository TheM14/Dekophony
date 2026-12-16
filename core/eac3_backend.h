#pragma once

#include "dekophony/eac3_decoder.h"
#include "dekophony_eac3.h"

namespace dekophony::eac3_backend {

std::unique_ptr<decoder::Decoder> make_pcm_reader(const char* path);
std::unique_ptr<decoder::Decoder> make_ffmpeg_decoder(const char* executable, const char* work_dir);

class ElementaryFile {
public:
    ElementaryFile(const char* path, const char* executable, const char* work_dir);
    ~ElementaryFile() { dekophony_eac3_input_destroy(input_); }
    ElementaryFile(const ElementaryFile&) = delete;
    ElementaryFile& operator=(const ElementaryFile&) = delete;
    Status check() const;
    bool needs_demux() const { return dekophony_eac3_input_needs_demux(input_) != 0; }
    Status prepare(std::string& path, std::uint64_t& frames);

private:
    dekophony_eac3_input* input_ = nullptr;
    Status created_;
};

struct Syncframe {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::uint64_t audio_frame_index = 0;
};

class SyncframeFile {
public:
    explicit SyncframeFile(const std::string& path);
    ~SyncframeFile() { dekophony_eac3_scan_destroy(scan_); }
    SyncframeFile(const SyncframeFile&) = delete;
    SyncframeFile& operator=(const SyncframeFile&) = delete;
    bool next(Syncframe& frame);
    const Status& status() const { return status_; }

private:
    dekophony_eac3_scan* scan_ = nullptr;
    Status status_;
};

}  // namespace dekophony::eac3_backend
