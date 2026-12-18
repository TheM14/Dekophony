#include "platform.h"

#include <cstdlib>
#include <cstdio>
#include <stdexcept>
#include <string_view>

#include "foundation/fs_utf8.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace dekophony::cli {

std::string executable_path() {
#if defined(_WIN32)
    std::vector<wchar_t> buffer(MAX_PATH);
    while (true) {
        const DWORD written =
            ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (written == 0) {
            return std::string();
        }
        if (written < buffer.size()) {
            return fs_utf8::from_path(std::filesystem::path(std::wstring(buffer.data(), written)));
        }
        buffer.resize(buffer.size() * 2u);
    }
#elif defined(__linux__)
    std::vector<char> buffer(4096u, '\0');
    const ssize_t written = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1u);
    return written > 0 ? std::string(buffer.data(), static_cast<std::size_t>(written))
                       : std::string();
#else
    return std::string();
#endif
}

std::vector<std::string> command_line_arguments(int argc, char** argv) {
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    int count = 0;
    LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    std::vector<std::string> arguments;
    if (wide == nullptr) {
        return arguments;
    }
    arguments.reserve(static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        const std::wstring_view text(wide[index]);
        const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0, nullptr,
                                               nullptr);
        std::string utf8(static_cast<std::size_t>(size), '\0');
        if (size > 0) {
            ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                  utf8.data(), size, nullptr, nullptr);
        }
        arguments.push_back(std::move(utf8));
    }
    ::LocalFree(wide);
    return arguments;
#else
    std::vector<std::string> arguments;
    arguments.reserve(static_cast<std::size_t>(argc));
    for (int index = 0; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
    return arguments;
#endif
}

bool prefers_chinese_help() {
#if defined(_WIN32)
    return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
#else
    // Inspect the message locale without changing numeric parsing for the CLI.
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* value = std::getenv(name);
        if (!value || !*value) { continue; }
        const std::string_view locale(value);
        const auto language = locale.substr(0, locale.find_first_of("_-.@"));
        return language.size() == 2 && (language[0] == 'z' || language[0] == 'Z') &&
               (language[1] == 'h' || language[1] == 'H');
    }
    return false;
#endif
}

void configure_console() {
#if defined(_WIN32)
    ::SetConsoleOutputCP(CP_UTF8);
#endif
}

void binary_stdin() {
#if defined(_WIN32)
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) {
        throw std::runtime_error("cannot switch stdin to binary mode");
    }
#endif
}

}  // namespace dekophony::cli
