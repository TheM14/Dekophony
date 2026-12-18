
#include <atomic>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "foundation/status.h"
#include "dekophony_core.h"
#include "task/task.h"
#include "eac3_backend.h"

// task and whichever frontend wants to stop it (plan 29.1/29.2).
struct dekophony_cancel_token {
    std::atomic<std::uint32_t> requested{0u};
};

namespace {

// Version 4 ends before bed_layout. Never read the new pointer from a
// smaller caller allocation. A missing layout follows the format default.
bool read_config(const dekophony_task_config* source, dekophony_task_config& dest) {
    if (!source) { return false; }
    if (source->struct_size == sizeof(dest)) {
        dest = *source;
        return true;
    }
    constexpr auto previous_size = offsetof(dekophony_task_config, bed_layout);
    if (source->struct_version != 4u || source->struct_size != previous_size) { return false; }
    std::memcpy(&dest, source, previous_size);
    return true;
}

// Select a backend here. The decoder module owns its sessions and PCM buffers.
std::unique_ptr<dekophony::decoder::Decoder> file_decoder(const dekophony_task_config& config) {
    if (config.bed_path && *config.bed_path) {
        return dekophony::eac3_backend::make_pcm_reader(config.bed_path);
    }
    return dekophony::eac3_backend::make_default_decoder();
}

}  // namespace

extern "C" {

dekophony_cancel_token* DEKOPHONY_CALL dekophony_cancel_token_create(void) {
    return new (std::nothrow) dekophony_cancel_token();
}

void DEKOPHONY_CALL dekophony_cancel_token_request(dekophony_cancel_token* token) {
    if (token != nullptr) {
        token->requested.store(1u, std::memory_order_relaxed);
    }
}

std::int32_t DEKOPHONY_CALL dekophony_cancel_token_is_requested(const dekophony_cancel_token* token) {
    return (token != nullptr && token->requested.load(std::memory_order_relaxed) != 0u) ? 1 : 0;
}

void DEKOPHONY_CALL dekophony_cancel_token_destroy(dekophony_cancel_token* token) { delete token; }

dekophony_error DEKOPHONY_CALL dekophony_task_validate(const dekophony_task_config* config,
                                     dekophony_validation_issue* issues, std::uint32_t capacity,
                                     std::uint32_t* count) {
    dekophony_task_config current{};
    if (!read_config(config, current)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    std::vector<dekophony_validation_issue> found;
    std::uint32_t errors = 0;
    const dekophony::Status status = dekophony::task::validate(current, &found, &errors, *file_decoder(current));
    if (count != nullptr) {
        *count = static_cast<std::uint32_t>(found.size());
    }
    if (issues != nullptr) {
        for (std::uint32_t i = 0; i < capacity && i < found.size(); ++i) {
            issues[i] = found[i];
        }
    }
    dekophony::record_error_detail(status);
    return status.ok() ? DEKOPHONY_OK : DEKOPHONY_ERR_INVALID_CONFIG;
}

dekophony_error DEKOPHONY_CALL dekophony_task_execute(const dekophony_task_config* config,
                                                      const dekophony_event_sink* sink,
                                                      dekophony_task_result* out) {
    return dekophony_task_execute_with_report(config, sink, out, nullptr, nullptr);
}

dekophony_error DEKOPHONY_CALL dekophony_task_execute_with_report(
    const dekophony_task_config* config, const dekophony_event_sink* sink,
    dekophony_task_result* out, dekophony_report_fn report, void* user) {
    return dekophony_task_execute_with_input(config, nullptr, sink, out, report, user);
}

dekophony_error DEKOPHONY_CALL dekophony_task_execute_with_input(
    const dekophony_task_config* config, const dekophony_input_selection* selection,
    const dekophony_event_sink* sink, dekophony_task_result* out, dekophony_report_fn report, void* user) {
    dekophony_task_config current{};
    if (!read_config(config, current)) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    dekophony_task_result local{};
    if (report && !out) { out = &local; }
    auto backend = file_decoder(current);
    dekophony::atmos::Statistics levels;
    const auto status = dekophony::task::run(current, sink, out, *backend, report ? &levels : nullptr, selection);
    if (!status.ok() && out && out->status == DEKOPHONY_TASK_OK) {
        out->status = DEKOPHONY_TASK_FAILED;
        out->error_code = static_cast<std::uint32_t>(status.code());
        std::snprintf(out->error_stage, sizeof(out->error_stage), "%s", status.stage().c_str());
        std::snprintf(out->error_message, sizeof(out->error_message), "%s", status.message().c_str());
    }
    if (report) {
        std::string json;
        const auto serialized = dekophony::task::result_to_json(*out, &json, &levels);
        if (!serialized.ok()) {
            dekophony::record_error_detail(serialized);
            return serialized.code();
        }
        report(user, json.c_str(), json.size());
    }
    dekophony::record_error_detail(status);
    return status.code();
}

dekophony_error DEKOPHONY_CALL dekophony_task_result_to_json(const dekophony_task_result* result, char* buffer,
                                           std::size_t capacity, std::size_t* needed) {
    if (result == nullptr) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    std::string json;
    const dekophony::Status status = dekophony::task::result_to_json(*result, &json);
    if (!status.ok()) {
        return status.code();
    }
    if (needed != nullptr) {
        *needed = json.size() + 1u;
    }
    if (buffer == nullptr) {
        return DEKOPHONY_OK;
    }
    if (capacity < json.size() + 1u) {
        return DEKOPHONY_ERR_INVALID_ARGUMENT;
    }
    std::memcpy(buffer, json.c_str(), json.size() + 1u);
    return DEKOPHONY_OK;
}

}  // extern "C"
