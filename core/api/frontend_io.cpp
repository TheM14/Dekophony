#include "api/frontend_io.h"

#include <cstring>
#include <string>

#include "dekophony/atmos_master_exporter.h"
#include "foundation/status.h"

namespace {

dekophony_error finish(const dekophony::Status& status) {
    dekophony::record_error_detail(status);
    return status.code();
}

dekophony_error invalid(const char* message) {
    return finish(dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT,
                                          dekophony::stage::kOutput, message));
}

}  // namespace

extern "C" {

dekophony_error DEKOPHONY_CALL dekophony_frontend_damf_path(
    const char* requested, const char* report, char* manifest, std::size_t capacity) {
    if (!requested || !manifest) { return invalid("missing DAMF path"); }
    const auto path = dekophony::atmos::damf_manifest_path(requested);
    if (capacity <= path.size()) { return invalid("insufficient DAMF path buffer"); }
    if (report && dekophony::atmos::is_damf_member(path, report)) {
        return invalid("--report-json would overwrite part of the DAMF master");
    }
    std::memcpy(manifest, path.c_str(), path.size() + 1u);
    return finish(dekophony::Status::success());
}

}  // extern "C"
