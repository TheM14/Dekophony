#include "joc_parser.h"

#include <algorithm>
#include <string>
#include <vector>

namespace dekophony::joc {
namespace {

using emdf::Container;

// A complete ID14 scores one point. Matching ID11 and ID14 group IDs
// add one more point only when ID14 passed the frame status checks.
int score_container_as_joc(const std::uint8_t* data, std::size_t size,
                           const emdf::Container& container) {
    const emdf::Payload* payload = container.find(kIdJoc);
    const emdf::Payload* oamd = container.find(kIdOamd);
    if (payload == nullptr || oamd == nullptr) {
        return 0;
    }
    bool parses = false;
    std::vector<std::uint8_t> bytes;
    if (emdf::extract_payload_bytes(data, size, *payload, &bytes).ok()) {
        dekophony_frame_params params;
        FrameSymbols symbols;
        if (parse_id14(bytes.data(), bytes.size(), &params, &symbols).ok()) {
            // The reference scores a payload by the frame status: an unsupported
            // downmix configuration (2), an unknown parameter-band count (4) or a
            // payload that ends inside joc_data (7) must not win the container
            // choice, because another candidate may carry the frame's complete
            // metadata.
            parses = params.status != DEKOPHONY_FRAME_STATUS_UNSUPPORTED_DMX &&
                     params.status != DEKOPHONY_FRAME_STATUS_BAD_PARAMETER_BAND &&
                     params.status != DEKOPHONY_FRAME_STATUS_TRUNCATED;
        }
    }
    const bool associated = oamd->has_group_id != 0u && payload->has_group_id != 0u &&
                            oamd->group_id == payload->group_id;
    if (associated && parses) {
        return 2;
    }
    return parses ? 1 : 0;
}

}  // namespace

Status find_joc_emdf(const std::uint8_t* data, std::size_t size, Container* out,
                     bool* present, bool* ignored_extra) {
    if (data == nullptr || out == nullptr) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kEmdf, "null buffer or output");
    }
    if (ignored_extra) { *ignored_extra = false; }
    std::vector<std::size_t> offsets;
    emdf::marker_offsets(data, size, &offsets);

    std::vector<Container> matches;
    std::size_t parse_errors = 0;
    std::string first_parse_error;
    for (const std::size_t start_bit : offsets) {
        Container candidate;
        const Status status = emdf::parse_at(data, size, start_bit, &candidate);
        if (!status.ok()) {
            ++parse_errors;
            if (first_parse_error.empty()) {
                first_parse_error = "@bit" + std::to_string(start_bit) + ": " + status.message();
            }
            continue;
        }
        if (candidate.find(kIdOamd) != nullptr && candidate.find(kIdJoc) != nullptr) {
            matches.push_back(candidate);
        }
    }

    if (matches.empty()) {
        if (present) {
            *present = false;
            return Status::success();
        }
        std::string message =
            "no contiguous EMDF container carrying ID11+ID14 in this syncframe (markers=" +
            std::to_string(offsets.size()) + ", parse_failures=" + std::to_string(parse_errors) +
            ")";
        if (!first_parse_error.empty()) {
            message += "; first candidate error " + first_parse_error;
        }
        return Status::fail(DEKOPHONY_ERR_EMDF_TRANSPORT, stage::kEmdf, message);
    }

    std::sort(matches.begin(), matches.end(),
              [](const Container& a, const Container& b) { return a.start_bit < b.start_bit; });

    // Ignore markers nested in the payload of an earlier matching container.
    std::vector<Container> top_level;
    for (const Container& candidate : matches) {
        bool nested = false;
        for (const Container& parent : top_level) {
            if (parent.start_bit < candidate.start_bit &&
                candidate.start_bit < parent.start_bit + parent.raw_size * 8u) {
                nested = true;
                break;
            }
        }
        if (!nested) {
            top_level.push_back(candidate);
        }
    }

    if (top_level.size() != 1u) {
        // Only a unique highest positive score may break the tie.
        int best = 0;
        const Container* winner = nullptr;
        int winners = 0;
        for (const Container& candidate : top_level) {
            const int score = score_container_as_joc(data, size, candidate);
            if (score > best) {
                best = score;
                winner = &candidate;
                winners = 1;
            } else if (score == best && score > 0) {
                ++winners;
            }
        }
        if (winner && winners == 1) {
            if (ignored_extra) { *ignored_extra = true; }
            if (present) { *present = true; }
            *out = *winner;
            return Status::success();
        }
        return Status::fail(DEKOPHONY_ERR_EMDF_TRANSPORT, stage::kEmdf,
                            "multiple top-level JOC EMDF containers (" +
                                std::to_string(top_level.size()) +
                                "); automatic selection is not defined");
    }
    if (present) { *present = true; }
    *out = top_level.front();
    return Status::success();
}

}  // namespace dekophony::joc
