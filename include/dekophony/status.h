#pragma once

#include <string>
#include <utility>

#include "dekophony/error.h"

namespace dekophony {

class Status {
public:
    Status() = default;

    static Status success() { return Status(); }

    static Status fail(joc_error code, std::string stage, std::string message) {
        Status s;
        s.code_ = code;
        s.stage_ = std::move(stage);
        s.message_ = std::move(message);
        return s;
    }

    bool ok() const { return code_ == JOC_OK; }
    joc_error code() const { return code_; }
    const std::string& stage() const { return stage_; }
    const std::string& message() const { return message_; }

private:
    joc_error code_ = JOC_OK;
    std::string stage_ = "none";
    std::string message_;
};

}  // namespace dekophony
