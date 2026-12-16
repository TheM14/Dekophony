#pragma once

#include <cstdint>
#include <new>
#include <string>

#include "dekophony/status.h"

// Include from the C entry point translation unit of each component only.
// Each library owns its own thread-local diagnostics.
namespace dekophony::module_api {
namespace {

struct Diagnostic {
    std::string stage;
    std::string message;
    const char* exception = nullptr;
};
thread_local Diagnostic diagnostic;

template<class F>
std::int32_t invoke(F operation) noexcept {
    diagnostic.exception = nullptr;
    diagnostic.stage.clear();
    diagnostic.message.clear();
    try {
        const auto status = operation();
        if (!status.ok()) {
            diagnostic.stage = status.stage();
            diagnostic.message = status.message();
        }
        return status.code();
    } catch (const std::bad_alloc&) {
        diagnostic.exception = "module allocation failed";
        return DEKOPHONY_ERR_OUT_OF_MEMORY;
    } catch (...) {
        diagnostic.exception = "unexpected exception in module";
        return DEKOPHONY_ERR_INTERNAL;
    }
}

inline const char* last_error(const char** stage) noexcept {
    if (stage) { *stage = diagnostic.exception ? "module" : diagnostic.stage.c_str(); }
    return diagnostic.exception ? diagnostic.exception : diagnostic.message.c_str();
}

inline Status invalid(const char* message) {
    return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "module", message);
}

}  // namespace
}  // namespace dekophony::module_api
