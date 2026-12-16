#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

// Paths inside this library are always UTF-8, on every platform.  std::filesystem
// stores UTF-16 on Windows and bytes elsewhere, and the narrow CRT uses the ANSI
// code page on Windows, so every path crosses into the OS through this shim: that
// is what makes non-ASCII names (Japanese, Chinese, ...) work.
namespace dekophony::fs_utf8 {

inline std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

inline std::string from_path(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// File handles and queries take a UTF-8 path: _wfopen on Windows, plain calls
// elsewhere.  Nothing else in the library may call the narrow CRT with a path.
std::FILE* fopen(const std::string& utf8_path, const char* mode);
// Temporary spool handle: on Windows the file is opened delete-on-close, so killing
// the process removes it instead of leaving a multi-gigabyte leftover behind.
// Private spools refuse to replace an existing path and are removed automatically.
std::FILE* fopen_spool(const std::string& utf8_path, bool private_file = false);
int remove(const std::string& utf8_path);
inline bool exists(const std::string& utf8_path) {
    std::error_code error;
    return std::filesystem::exists(to_path(utf8_path), error);
}

bool is_directory(const std::string& utf8_path);
std::uintmax_t file_size(const std::string& utf8_path, std::error_code& error);
std::string temp_directory();

// Resolves an executable reference to a concrete path.  A reference that carries a
// directory separator is a location the caller chose, so it is kept verbatim when
// it names a runnable file and rejected otherwise; a bare name is looked up on PATH
// (through PATHEXT on Windows).  Empty means "could not be resolved", which lets a
// caller report the name it was given instead of starting a child process that the
// shell would have to find.
std::string find_executable(const std::string& reference);

// Streams: std::ifstream/ofstream accept a std::filesystem::path, which is the
// portable way to open a UTF-8 path.
inline std::ifstream open_input(const std::string& utf8_path) {
    return std::ifstream(to_path(utf8_path), std::ios::binary);
}

std::ofstream open_output(const std::string& utf8_path);

}  // namespace dekophony::fs_utf8
