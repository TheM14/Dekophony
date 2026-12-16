#include "dekophony/metadata_inspection.h"

#include <string>
#include <vector>

#include "bitstream/bed_layout.h"
#include "bitstream/joc_parser.h"
#include "foundation/stages.h"

namespace dekophony::rebuild {
namespace {

Status extract_oamd(std::span<const std::uint8_t> bytes, const emdf::Container& container,
                    std::vector<std::uint8_t>& payload) {
    const auto* entry = container.find(dekophony::joc::kIdOamd);
    if (!entry) {
        return Status::fail(DEKOPHONY_ERR_EMDF_TRANSPORT, stage::kEmdf, "EMDF container has no ID11 payload");
    }
    return emdf::extract_payload_bytes(bytes.data(), bytes.size(), *entry, &payload);
}

}  // namespace

Status inspect_metadata(std::span<const std::uint8_t> bytes, std::uint64_t frame_index,
                        std::optional<MetadataSummary>& summary) {
    summary.reset();
    bool present = false;
    emdf::Container container;
    auto status = dekophony::joc::find_joc_emdf(bytes.data(), bytes.size(), &container, &present);
    if (!status.ok() || !present) { return status; }

    const auto frame_error = [frame_index](const Status& s) {
        return Status::fail(s.code(), s.stage(), "frame " + std::to_string(frame_index) + ": " + s.message());
    };
    dekophony_frame_params params{};
    status = dekophony::joc::parse_joc_container(bytes.data(), bytes.size(), container, &params, nullptr);
    if (!status.ok()) { return frame_error(status); }

    // The diagnostic report retains the legacy single-block ID11 view.
    std::vector<std::uint8_t> payload;
    status = extract_oamd(bytes, container, payload);
    if (!status.ok()) { return status; }
    oamd::OamdUpdate update;
    status = oamd::parse_id11(payload.data(), payload.size(), &update);
    if (!status.ok()) { return frame_error(status); }
    summary = MetadataSummary{static_cast<std::uint32_t>(container.payload_count),
                              params.n_objects, update.object_count, params.clipgain};
    return Status::success();
}

std::optional<audio::ProgramTrim> probe_trim(std::span<const std::uint8_t> bytes) {
    bool present = false;
    emdf::Container container;
    std::vector<std::uint8_t> payload;
    oamd::OamdUpdate update;
    if (dekophony::joc::find_joc_emdf(bytes.data(), bytes.size(), &container, &present).ok() && present &&
        extract_oamd(bytes, container, payload).ok() &&
        oamd::parse_id11_state(payload.data(), payload.size(), &update).ok() && update.has_trim) {
        return update.trim;
    }
    return std::nullopt;
}

std::optional<BedDescription> describe_bed(const audio::ProgramState& program) {
    const auto bed = dekophony::joc::scene_bed_layout(program);
    if (!bed.present) { return std::nullopt; }
    return BedDescription{*bed.name ? bed.name : "custom", static_cast<unsigned>(bed.channels.size())};
}

}  // namespace dekophony::rebuild
