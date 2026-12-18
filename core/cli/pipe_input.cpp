#include "pipe_input.h"

#include <array>
#include <stdexcept>

#include "dekophony/eac3_reader.h"
#include "foundation/fs_utf8.h"

namespace dekophony::cli {

void ElementaryPipe::open(const std::string& work_dir) {
    directory_ = fs_utf8::private_directory(work_dir);
    if (directory_.empty()) { throw std::runtime_error("cannot create a temporary input directory"); }
    path_ = fs_utf8::from_path(fs_utf8::to_path(directory_) / "stdin.eac3");
    file_ = fs_utf8::open_output(path_);
    if (!file_) { throw std::runtime_error("cannot open temporary E-AC-3 input"); }
}

void ElementaryPipe::read(std::istream& input, std::uint64_t limit) {
    eac3::FrameReader reader;
    std::array<std::uint8_t, 4096> buffer;
    bool done = false;
    while (!done) {
        input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
        if (input.bad() || (!input && !input.eof())) { throw std::runtime_error("cannot read stdin"); }
        reader.push(buffer.data(), static_cast<std::size_t>(input.gcount()));
        if (input.eof()) {
            reader.finish();
            done = true;
        }
        eac3::Frame frame;
        while (reader.next(&frame) == eac3::FrameReader::Next::Ok) {
            // Stop on the next independent frame, preserving dependent substreams.
            if (limit && frame.audio_frame_index >= limit) {
                done = true;
                break;
            }
            file_.write(reinterpret_cast<const char*>(frame.data), static_cast<std::streamsize>(frame.size));
            if (!file_) { throw std::runtime_error("cannot write temporary E-AC-3 input"); }
        }
        if (reader.error() != DEKOPHONY_OK) { throw std::runtime_error(reader.error_message()); }
    }
    if (!reader.frames_emitted()) { throw std::runtime_error("empty E-AC-3 input"); }
    file_.close();
    if (!file_) { throw std::runtime_error("cannot finish temporary E-AC-3 input"); }
}

ElementaryPipe::~ElementaryPipe() {
    if (file_.is_open()) { file_.close(); }
    fs_utf8::remove_temporary_file(directory_, "stdin.eac3");
}

}  // namespace dekophony::cli
