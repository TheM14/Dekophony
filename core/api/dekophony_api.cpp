
#include "dekophony_core.h"

#include <cstring>
#include <string>

#include "dekophony/eac3_reader.h"
#include "emdf_parser.h"
#include "foundation/status.h"
#include "dekophony/bitstream_api.h"

namespace {

dekophony_error finish(const dekophony::Status& status) {
    dekophony::record_error_detail(status);
    return status.code();
}

dekophony_error arg_fail(const char* message) {
    return finish(dekophony::Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "core", message));
}

void fill_emdf_info(const dekophony::emdf::Container& container, dekophony_emdf_info* out) {
    std::memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(dekophony_emdf_info);
    out->struct_version = DEKOPHONY_EMDF_INFO_VERSION;
    out->start_bit = static_cast<std::uint32_t>(container.start_bit);
    out->container_bytes = static_cast<std::uint32_t>(container.raw_size);
    out->payload_count = static_cast<std::uint32_t>(container.payload_count);
    for (std::size_t i = 0; i < container.payload_count; ++i) {
        out->payloads[i].id = container.payloads[i].id;
        out->payloads[i].sample_offset = container.payloads[i].sample_offset;
        out->payloads[i].bit_offset = static_cast<std::uint32_t>(container.payloads[i].bit_offset);
        out->payloads[i].size = static_cast<std::uint32_t>(container.payloads[i].size);
    }
}

}  // namespace

extern "C" {

std::uint32_t DEKOPHONY_CALL dekophony_abi_version(void) { return DEKOPHONY_ABI_VERSION; }

const char* DEKOPHONY_CALL dekophony_version_string(void) { return DEKOPHONY_VERSION_STRING; }

std::uint32_t DEKOPHONY_CALL dekophony_event_size(void) { return static_cast<std::uint32_t>(sizeof(dekophony_event)); }
std::uint32_t DEKOPHONY_CALL dekophony_task_config_size(void) {
    return static_cast<std::uint32_t>(sizeof(dekophony_task_config));
}
std::uint32_t DEKOPHONY_CALL dekophony_task_result_size(void) {
    return static_cast<std::uint32_t>(sizeof(dekophony_task_result));
}

const char* DEKOPHONY_CALL dekophony_build_info(void) {
    static const std::string info = [] {
        std::string text = "dekophony_core " DEKOPHONY_VERSION_STRING " (";
#if defined(_MSC_VER)
        text += "msvc " + std::to_string(_MSC_VER);
#elif defined(__clang__)
        text += std::string("clang ") + __clang_version__;
#elif defined(__GNUC__)
        text += "gcc " + std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__);
#else
        text += "unknown-compiler";
#endif
#if defined(_M_AMD64) || defined(__x86_64__)
        text += ", x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
        text += ", arm64";
#elif defined(_M_IX86) || defined(__i386__)
        text += ", x86";
#endif
        text += ", c++";
        text += std::to_string(static_cast<long long>(__cplusplus / 100 % 100));
        text += ")";
        return text;
    }();
    return info.c_str();
}

const char* DEKOPHONY_CALL dekophony_error_name(dekophony_error code) {
    switch (code) {
        case DEKOPHONY_OK: return "DEKOPHONY_OK";
        case DEKOPHONY_ERR_INVALID_ARGUMENT: return "DEKOPHONY_ERR_INVALID_ARGUMENT";
        case DEKOPHONY_ERR_INVALID_CONFIG: return "DEKOPHONY_ERR_INVALID_CONFIG";
        case DEKOPHONY_ERR_OUT_OF_MEMORY: return "DEKOPHONY_ERR_OUT_OF_MEMORY";
        case DEKOPHONY_ERR_IO: return "DEKOPHONY_ERR_IO";
        case DEKOPHONY_ERR_UNSUPPORTED_PLATFORM: return "DEKOPHONY_ERR_UNSUPPORTED_PLATFORM";
        case DEKOPHONY_ERR_LIBRARY_MISSING: return "DEKOPHONY_ERR_LIBRARY_MISSING";
        case DEKOPHONY_ERR_INPUT_NOT_FOUND: return "DEKOPHONY_ERR_INPUT_NOT_FOUND";
        case DEKOPHONY_ERR_INPUT_FORMAT: return "DEKOPHONY_ERR_INPUT_FORMAT";
        case DEKOPHONY_ERR_EAC3_SYNCFRAME: return "DEKOPHONY_ERR_EAC3_SYNCFRAME";
        case DEKOPHONY_ERR_EMDF_TRANSPORT: return "DEKOPHONY_ERR_EMDF_TRANSPORT";
        case DEKOPHONY_ERR_EMDF_SYNTAX: return "DEKOPHONY_ERR_EMDF_SYNTAX";
        case DEKOPHONY_ERR_JOC_SYNTAX: return "DEKOPHONY_ERR_JOC_SYNTAX";
        case DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT: return "DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT";
        case DEKOPHONY_ERR_OAMD_SYNTAX: return "DEKOPHONY_ERR_OAMD_SYNTAX";
        case DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT: return "DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT";
        case DEKOPHONY_ERR_BITSTREAM_TRUNCATED: return "DEKOPHONY_ERR_BITSTREAM_TRUNCATED";
        case DEKOPHONY_ERR_BITSTREAM_PADDING: return "DEKOPHONY_ERR_BITSTREAM_PADDING";
        case DEKOPHONY_ERR_HRTF_NOT_FOUND: return "DEKOPHONY_ERR_HRTF_NOT_FOUND";
        case DEKOPHONY_ERR_HRTF_FORMAT: return "DEKOPHONY_ERR_HRTF_FORMAT";
        case DEKOPHONY_ERR_HRTF_VERSION: return "DEKOPHONY_ERR_HRTF_VERSION";
        case DEKOPHONY_ERR_HRTF_HASH: return "DEKOPHONY_ERR_HRTF_HASH";
        case DEKOPHONY_ERR_HRTF_UNSUPPORTED_CONVENTION: return "DEKOPHONY_ERR_HRTF_UNSUPPORTED_CONVENTION";
        case DEKOPHONY_ERR_LAYOUT_UNSUPPORTED: return "DEKOPHONY_ERR_LAYOUT_UNSUPPORTED";
        case DEKOPHONY_ERR_RENDER_FAILED: return "DEKOPHONY_ERR_RENDER_FAILED";
        case DEKOPHONY_ERR_OUTPUT_OPEN: return "DEKOPHONY_ERR_OUTPUT_OPEN";
        case DEKOPHONY_ERR_OUTPUT_WRITE: return "DEKOPHONY_ERR_OUTPUT_WRITE";
        case DEKOPHONY_ERR_OUTPUT_CLIP_ABORT: return "DEKOPHONY_ERR_OUTPUT_CLIP_ABORT";
        case DEKOPHONY_ERR_ADM_VALIDATION: return "DEKOPHONY_ERR_ADM_VALIDATION";
        case DEKOPHONY_ERR_CANCELLED: return "DEKOPHONY_ERR_CANCELLED";
        case DEKOPHONY_ERR_STATE: return "DEKOPHONY_ERR_STATE";
        case DEKOPHONY_ERR_NOT_SUPPORTED: return "DEKOPHONY_ERR_NOT_SUPPORTED";
        case DEKOPHONY_ERR_INTERNAL: return "DEKOPHONY_ERR_INTERNAL";
        default: return "DEKOPHONY_ERR_UNKNOWN";
    }
}

const char* DEKOPHONY_CALL dekophony_error_stage(dekophony_error code) {
    switch (code) {
        case DEKOPHONY_ERR_EAC3_SYNCFRAME:
        case DEKOPHONY_ERR_INPUT_NOT_FOUND:
        case DEKOPHONY_ERR_INPUT_FORMAT:
            return dekophony::stage::kEac3;
        case DEKOPHONY_ERR_EMDF_TRANSPORT:
        case DEKOPHONY_ERR_EMDF_SYNTAX:
            return "emdf";
        case DEKOPHONY_ERR_JOC_SYNTAX:
        case DEKOPHONY_ERR_JOC_UNSUPPORTED_VARIANT:
            return "joc";
        case DEKOPHONY_ERR_OAMD_SYNTAX:
        case DEKOPHONY_ERR_OAMD_UNSUPPORTED_VARIANT:
            return "oamd";
        case DEKOPHONY_ERR_BITSTREAM_TRUNCATED:
        case DEKOPHONY_ERR_BITSTREAM_PADDING:
            return "bitstream";
        case DEKOPHONY_ERR_HRTF_NOT_FOUND:
        case DEKOPHONY_ERR_HRTF_FORMAT:
        case DEKOPHONY_ERR_HRTF_VERSION:
        case DEKOPHONY_ERR_HRTF_HASH:
        case DEKOPHONY_ERR_HRTF_UNSUPPORTED_CONVENTION:
            return "hrtf";
        case DEKOPHONY_ERR_LAYOUT_UNSUPPORTED:
        case DEKOPHONY_ERR_RENDER_FAILED:
            return "render";
        case DEKOPHONY_ERR_OUTPUT_OPEN:
        case DEKOPHONY_ERR_OUTPUT_WRITE:
        case DEKOPHONY_ERR_OUTPUT_CLIP_ABORT:
        case DEKOPHONY_ERR_ADM_VALIDATION:
            return "output";
        case DEKOPHONY_ERR_CANCELLED:
        case DEKOPHONY_ERR_STATE:
        case DEKOPHONY_ERR_NOT_SUPPORTED:
        case DEKOPHONY_ERR_INTERNAL:
            return "task";
        default:
            return "core";
    }
}

const char* DEKOPHONY_CALL dekophony_last_error_detail(void) { return dekophony::last_error_detail.c_str(); }

dekophony_error DEKOPHONY_CALL dekophony_parse_id14(const std::uint8_t* payload, std::size_t payload_size,
                                 dekophony_frame_params* out_params) {
    if (payload == nullptr || out_params == nullptr || payload_size == 0) {
        return arg_fail("dekophony_parse_id14 requires a non-empty payload and an output struct");
    }
    return finish(dekophony::joc::parse_id14(payload, payload_size, out_params, nullptr));
}

dekophony_error DEKOPHONY_CALL dekophony_parse_eac3_frame(const std::uint8_t* frame, std::size_t frame_size,
                                       dekophony_frame_params* out_params, dekophony_emdf_info* out_emdf) {
    if (frame == nullptr || out_params == nullptr || frame_size == 0) {
        return arg_fail("dekophony_parse_eac3_frame requires a frame and an output struct");
    }
    dekophony::emdf::Container container;
    const dekophony::Status status =
        dekophony::joc::parse_eac3_frame(frame, frame_size, out_params, &container, nullptr);
    if (!status.ok()) {
        return finish(status);
    }
    if (out_emdf != nullptr) {
        fill_emdf_info(container, out_emdf);
    }
    return DEKOPHONY_OK;
}

dekophony_error DEKOPHONY_CALL dekophony_extract_payload(const std::uint8_t* frame, std::size_t frame_size,
                                      const dekophony_emdf_payload_info* payload, std::uint8_t* out,
                                      std::size_t out_capacity, std::size_t* out_size) {
    if (frame == nullptr || payload == nullptr || out_size == nullptr) {
        return arg_fail("dekophony_extract_payload requires frame, payload and out_size");
    }
    *out_size = payload->size;
    if (out == nullptr) {
        return DEKOPHONY_OK;
    }
    if (out_capacity < payload->size) {
        return arg_fail("dekophony_extract_payload output buffer too small");
    }
    dekophony::emdf::Payload entry;
    entry.id = payload->id;
    entry.sample_offset = payload->sample_offset;
    entry.bit_offset = payload->bit_offset;
    entry.size = payload->size;
    std::vector<std::uint8_t> bytes;
    const dekophony::Status status = dekophony::emdf::extract_payload_bytes(frame, frame_size, entry, &bytes);
    if (!status.ok()) {
        return finish(status);
    }
    if (!bytes.empty()) {
        std::memcpy(out, bytes.data(), bytes.size());
    }
    *out_size = bytes.size();
    return DEKOPHONY_OK;
}

dekophony_error DEKOPHONY_CALL dekophony_eac3_frame_bytes(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                       std::size_t* out_frame_bytes) {
    if (data == nullptr || out_frame_bytes == nullptr) {
        return arg_fail("dekophony_eac3_frame_bytes requires data and out_frame_bytes");
    }
    const dekophony_error code = dekophony::eac3::FrameReader::frame_bytes(data, size, offset, out_frame_bytes);
    if (code != DEKOPHONY_OK) {
        return finish(dekophony::Status::fail(code, dekophony::stage::kEac3,
                                        "invalid or truncated E-AC-3 syncframe at byte " +
                                            std::to_string(offset)));
    }
    return DEKOPHONY_OK;
}

dekophony_error DEKOPHONY_CALL dekophony_check_id14_padding(const std::uint8_t* payload, std::size_t payload_size,
                                         std::uint32_t* out_trailing_bits) {
    if (payload == nullptr || payload_size == 0) {
        return arg_fail("dekophony_check_id14_padding requires a payload");
    }
    return finish(dekophony::joc::check_id14_padding(payload, payload_size, out_trailing_bits));
}

}  // extern "C"
