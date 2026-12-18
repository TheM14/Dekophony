#include "foundation/fs_utf8.h"

#include <cstring>
#include <fstream>
#include <random>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace dekophony::fs_utf8 {

namespace fs = std::filesystem;

std::FILE* fopen(const std::string& utf8_path, const char* mode) {
#if defined(_WIN32)
    const std::wstring wide_mode(mode, mode + std::strlen(mode));
    return ::_wfopen(to_path(utf8_path).c_str(), wide_mode.c_str());
#else
    return std::fopen(utf8_path.c_str(), mode);
#endif
}

std::FILE* fopen_spool(const std::string& utf8_path, bool private_file) {
#if defined(_WIN32)
    // Delete-on-close handed to the CRT: if the process is killed the file goes with
    // it, which is what stops an aborted run from leaving hundreds of gigabytes.
    HANDLE handle = ::CreateFileW(
        to_path(utf8_path).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
        private_file ? 0 : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, private_file ? CREATE_NEW : CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    const int descriptor = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_BINARY);
    if (descriptor == -1) {
        ::CloseHandle(handle);
        return nullptr;
    }
    auto* file = ::_fdopen(descriptor, "wb+");
    if (!file) { ::_close(descriptor); }
    return file;
#else
    if (!private_file) { return std::fopen(utf8_path.c_str(), "wb+"); }
    auto* file = std::fopen(utf8_path.c_str(), "w+bx");
    if (file && ::unlink(utf8_path.c_str()) != 0) {
        std::fclose(file);
        return nullptr;
    }
    return file;
#endif
}

int remove(const std::string& utf8_path) {
#if defined(_WIN32)
    return ::_wremove(to_path(utf8_path).c_str());
#else
    return std::remove(utf8_path.c_str());
#endif
}

bool is_directory(const std::string& utf8_path) {
    std::error_code error;
    return fs::is_directory(to_path(utf8_path), error);
}

std::uintmax_t file_size(const std::string& utf8_path, std::error_code& error) {
    return fs::file_size(to_path(utf8_path), error);
}

std::string temp_directory() {
    std::error_code error;
    const fs::path directory = fs::temp_directory_path(error);
    return error ? std::string(".") : from_path(directory);
}

std::string private_directory(const std::string& parent) {
    const auto base = to_path(parent.empty() ? temp_directory() : parent);
    std::error_code ec;
    fs::create_directories(base, ec);
    if (!ec) {
        std::random_device random;
        for (int attempt = 0; attempt < 8; ++attempt) {
            const auto dir = base / ("dekophony_input_" + std::to_string(random()));
            if (fs::create_directory(dir, ec)) { return from_path(dir); }
            if (ec) { break; }
        }
    }
    return {};
}

void remove_temporary_file(std::string& directory, const char* name) {
    if (directory.empty()) { return; }
    const auto dir = to_path(directory);
    std::error_code ignored;
    fs::remove(dir / name, ignored);
    fs::remove(dir, ignored);
    directory.clear();
}

std::ofstream open_output(const std::string& utf8_path) {
    return std::ofstream(to_path(utf8_path), std::ios::binary);
}

}  // namespace dekophony::fs_utf8
