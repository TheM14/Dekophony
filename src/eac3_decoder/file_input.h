#pragma once

#include "joc/eac3_decoder.h"

namespace joc::decoder {

// Frontend-only configuration. Decoder clients need only joc/eac3_decoder.h.
std::unique_ptr<Decoder> make_ffmpeg_decoder(std::string executable, std::string work_dir);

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

}  // namespace joc::decoder
