#pragma once

#include "dekophony_core.h"

// Private C calls for the CLI shipped with this build. Keep output paths,
// format decisions and channel tables owned by their respective components.
// No C++ objects or allocated buffers change owners across this boundary.
#ifdef __cplusplus
extern "C" {
#endif

// Provide space for the requested UTF-8 path plus ".atmos" and a terminator.
// Check the report against all three members of the resolved master.
DEKOPHONY_API dekophony_error DEKOPHONY_CALL dekophony_frontend_damf_path(
    const char* requested, const char* report, char* manifest, size_t capacity);

#ifdef __cplusplus
}
#endif
