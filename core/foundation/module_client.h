#pragma once

#include <cstdint>

#include "dekophony/status.h"

namespace dekophony {

// Copy borrowed diagnostics before making another call into the module.
template<class LastError>
Status module_status(std::int32_t code, LastError last_error) {
    if (code == DEKOPHONY_OK) { return Status::success(); }
    const char* stage = nullptr;
    const char* message = last_error(&stage);
    return Status::fail(static_cast<dekophony_error>(code), stage, message);
}

}  // namespace dekophony
