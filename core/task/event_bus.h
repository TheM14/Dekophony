
#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "dekophony_core.h"

namespace dekophony::telemetry {

const char* stage_name(dekophony_stage stage);

class EventBus {
public:
    EventBus() = default;
    explicit EventBus(const dekophony_event_sink* sink);

    void set_totals(std::uint64_t total_frames, std::uint64_t total_samples);
    void set_backend(std::uint32_t backend) { backend_ = backend; }

    // Generic emit; `message` is truncated into the 256-byte field.
    void emit(std::uint32_t type, dekophony_stage stage, std::uint32_t log_level, const std::string& message,
              dekophony_error code = DEKOPHONY_OK);

    void progress(std::uint64_t frame, std::uint64_t sample, std::uint64_t output_samples, std::uint64_t output_bytes,
                  double output_seconds);
    void stage(dekophony_stage stage, const std::string& message = std::string());
    void info(const std::string& message) { emit(DEKOPHONY_EV_LOG, stage_, DEKOPHONY_LOG_INFO, message); }
    void warning(const std::string& message)
    {
        ++warning_count_;
        emit(DEKOPHONY_EV_WARNING, stage_, DEKOPHONY_LOG_WARNING, message);
    }
    void error(dekophony_error code, const std::string& stage_text, const std::string& message)
    {
        ++error_count_;
        emit(DEKOPHONY_EV_ERROR, stage_, DEKOPHONY_LOG_ERROR,
             (stage_text.empty() ? message : stage_text + ": " + message), code);
    }

    std::uint64_t sequence() const { return sequence_; }
    std::uint32_t warning_count() const { return warning_count_; }
    std::uint32_t error_count() const { return error_count_; }
    double elapsed_seconds() const;

private:
    void publish(dekophony_event* event);

    dekophony_event_sink sink_{};
    bool has_sink_ = false;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    std::uint64_t sequence_ = 0;
    std::uint64_t total_frames_ = 0;
    std::uint64_t total_samples_ = 0;
    std::uint32_t backend_ = 0;
    std::uint32_t warning_count_ = 0;
    std::uint32_t error_count_ = 0;
    dekophony_stage stage_ = DEKOPHONY_STAGE_IDLE;
};

}  // namespace dekophony::telemetry
