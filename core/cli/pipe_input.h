#pragma once

#include <cstdint>
#include <fstream>
#include <string>

namespace dekophony::cli {

// JOC metadata and core PCM are read by independent file cursors. Retain
// just the compressed syncframes until both consumers have finished.
class ElementaryPipe {
public:
    void open(const std::string& work_dir);
    void read(std::istream& input, std::uint64_t limit);
    const std::string& path() const { return path_; }
    ~ElementaryPipe();

private:
    std::string directory_, path_;
    std::ofstream file_;
};

}  // namespace dekophony::cli
