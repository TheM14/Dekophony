#include "joc_parser.h"
#include "foundation/bit_reader.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace dekophony::joc {
namespace {

using emdf::Container;

// Only pay for an audio-block walk when the marker could start a skipfld
// shorter than its EMDF container. These ten bits are a hint, never a source
// of field boundaries. A contiguous parse may succeed on unrelated mantissas.
bool may_span_fields(const std::uint8_t* data, std::size_t size, std::size_t start) {
    if (start < 10 || start + 32 > size * 8) { return false; }
    bits::BitReader reader;
    reader.reset(data, size, start - 10);
    if (!reader.read(1)) { return false; } // skiple
    const auto field_bytes = reader.read(9);
    reader.skip(16); // EMDF syncword
    const auto declared = 4u + reader.read(16);
    return field_bytes >= 2 && (field_bytes < 4 || (declared > field_bytes && declared <= size));
}

Status parse_candidate(const std::uint8_t* data, std::size_t size, std::size_t start,
                       std::span<const eac3::SkipField> fields, Container* out) {
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].start_bit != start) { continue; }
        // Only the actual skip bytes of this syncframe are consecutive.
        // The EMDF length limits the container even if more fields follow.
        std::vector<emdf::Fragment> parts;
        for (const auto& field : fields.subspan(i)) {
            parts.push_back({field.start_bit, field.bytes * 8});
        }
        return emdf::parse_fragments(data, size, parts, out);
    }
    return emdf::parse_at(data, size, start, out);
}

bool contains_marker(const Container& parent, std::size_t start) {
    if (start <= parent.start_bit) { return false; }
    if (parent.fragments.empty()) { return start < parent.start_bit + parent.raw_size * 8; }
    return std::any_of(parent.fragments.begin(), parent.fragments.end(), [start](const auto& part) {
        return start >= part.start_bit && start < part.start_bit + part.bits;
    });
}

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
    std::vector<eac3::SkipField> fields;
    if (std::any_of(offsets.begin(), offsets.end(), [&](auto bit) { return may_span_fields(data, size, bit); })) {
        fields = eac3::read_skip_fields({data, size});
    }

    std::vector<Container> matches;
    std::size_t parse_errors = 0;
    std::string first_parse_error;
    for (const std::size_t start_bit : offsets) {
        Container candidate;
        const Status status = parse_candidate(data, size, start_bit, fields, &candidate);
        if (!status.ok()) {
            ++parse_errors;
            if (first_parse_error.empty()) {
                first_parse_error = "@bit" + std::to_string(start_bit) + ": " + status.message();
            }
            continue;
        }
        if (candidate.find(kIdOamd) != nullptr && candidate.find(kIdJoc) != nullptr) {
            matches.push_back(std::move(candidate));
        }
    }

    if (matches.empty()) {
        if (present) {
            *present = false;
            return Status::success();
        }
        std::string message =
            "no complete EMDF container carrying ID11+ID14 in this syncframe (markers=" +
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
    for (Container& candidate : matches) {
        bool nested = false;
        for (const Container& parent : top_level) {
            if (contains_marker(parent, candidate.start_bit)) {
                nested = true;
                break;
            }
        }
        if (!nested) {
            top_level.push_back(std::move(candidate));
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
    *out = std::move(top_level.front());
    return Status::success();
}

Status extract_eac3_payload(const std::uint8_t* frame, std::size_t size, const emdf::Payload& entry,
                            std::vector<std::uint8_t>* bytes) {
    // The stable C directory contains physical start offsets and byte counts
    // only. Recover the range list from the caller's original syncframe.
    Container c;
    bool present = false;
    if (find_joc_emdf(frame, size, &c, &present).ok() && present) {
        const auto* p = c.find(entry.id);
        if (p && p->bit_offset == entry.bit_offset && p->size == entry.size) {
            return emdf::extract_payload_bytes(frame, size, *p, bytes);
        }
    }
    return emdf::extract_payload_bytes(frame, size, entry, bytes);
}

}  // namespace dekophony::joc
