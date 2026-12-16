#pragma once

#include <fstream>
#include <vector>

#include "dekophony/eac3_reader.h"
#include "dekophony/eac3_decoder.h"

namespace dekophony::decoder {

// Frontend-only configuration. Decoder clients need only dekophony/eac3_decoder.h.
std::unique_ptr<Decoder> make_ffmpeg_decoder(std::string executable, std::string work_dir);

// Incremental file adapter for the same FrameReader used by the Rebuilder.
// Consume the borrowed frame bytes before calling next() again.
class SyncframeFile {
public:
    explicit SyncframeFile(const std::string& path);
    bool next(eac3::Frame& frame);
    const Status& status() const { return status_; }

private:
    std::ifstream input_;
    std::vector<std::uint8_t> chunk_;
    eac3::FrameReader reader_;
    Status status_;
    bool finished_ = false;
};

// Count complete syncframes grouped into audio frames, up to the first error.
std::uint64_t count_audio_frames(const std::string& path);

// Optional container demux, independent of the PCM backend. The extracted
// stream remains available to metadata-only clients until destruction.
class ElementaryFile {
public:
    ElementaryFile(const char* path, const char* executable, const char* work_dir);
    ~ElementaryFile();
    ElementaryFile(const ElementaryFile&) = delete;
    ElementaryFile& operator=(const ElementaryFile&) = delete;
    Status check() const;
    Status prepare();
    bool needs_demux() const { return !elementary_; }
    const std::string& path() const { return path_; }

private:
    std::string input_, path_, executable_, work_dir_, temp_dir_;
    bool elementary_ = false;
};

}  // namespace dekophony::decoder
