#include "runner.h"

#include <filesystem>
#include <fstream>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "foundation/fs_utf8.h"
#include "foundation/sha256.h"

namespace bench {
namespace fs = std::filesystem;

void identify(Version version, uint32_t expected_abi, const char* expected_path) {
    // Resolve the library that actually supplied this function, even if a
    // different build of the same library is on the loader's search path.
#ifdef _WIN32
    HMODULE module = nullptr;
    constexpr DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    CHECK(GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(version), &module));
    wchar_t name[32768];
    const auto length = GetModuleFileNameW(module, name, 32768);
    CHECK(length && length < 32768);
    const auto path = fs::canonical(name);
#else
    Dl_info info{};
    CHECK(dladdr(reinterpret_cast<const void*>(version), &info) && info.dli_fname);
    const auto path = fs::canonical(info.dli_fname);
#endif
    std::ifstream file(path, std::ios::binary);
    CHECK(file);
    dekophony::crypto::Sha256 hash;
    char bytes[16384];
    do {
        file.read(bytes, sizeof(bytes));
        hash.update(bytes, static_cast<std::size_t>(file.gcount()));
    } while (file);
    CHECK(file.eof() && !file.bad());
    const auto abi = version();
    std::printf("module=%s abi=%u sha256=%s sha256_backend=%s\n",
                dekophony::fs_utf8::from_path(path).c_str(), abi, hash.finish_hex().c_str(),
                dekophony::crypto::Sha256::backend_name());
    CHECK(abi == expected_abi);
    CHECK(fs::equivalent(path, expected_path));
}

}  // namespace bench
