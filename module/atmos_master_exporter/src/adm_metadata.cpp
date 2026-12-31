#include "adm_metadata.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "dekophony_version.h"
#include "foundation/py_num.h"

namespace dekophony::atmos::adm {

namespace {

std::string hex4(std::uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04x", value);
    return std::string(buffer);
}

std::string hex8(std::uint32_t value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%08x", value);
    return std::string(buffer);
}

void put_u16(std::string* out, std::uint16_t value) {
    char buffer[2];
    std::memcpy(buffer, &value, 2);
    out->append(buffer, 2);
}

void put_u32(std::string* out, std::uint32_t value) {
    char buffer[4];
    std::memcpy(buffer, &value, 4);
    out->append(buffer, 4);
}

std::uint8_t checksum(const std::string& segment) {
    int sum = static_cast<int>(segment.size());
    for (const char raw : segment) {
        sum += static_cast<unsigned char>(raw);
    }
    return static_cast<std::uint8_t>((~sum + 1) & 0xFF);
}

// OAMD trim element warp mode as the dbmd, DAMF and AXML warp field carry it:
// 0 normal, 1 warping, 2 downmix_pl2x, 3 downmix_loro.
std::uint32_t trim_warp_mode(const audio::ProgramTrim* trim) {
    if (trim == nullptr) {
        return 0;
    }
    return std::min<std::uint32_t>(trim->warp_mode, 3u);
}

// Trim records carry the balance as a sign bit plus a 7-bit magnitude on a
// 1/127 grid.
std::uint8_t balance_byte(double value) {
    const long long magnitude =
        std::min<long long>(pynum::py_round(std::fabs(value) * 127.0), 127);
    return static_cast<std::uint8_t>(static_cast<unsigned>(magnitude) |
                                     (value < 0.0 ? 0x80u : 0x00u));
}

void append_trim_records(const audio::ProgramTrim& trim, std::string* out) {
    out->append("<DolbyTrimModeSetup>");
    for (int index = 0; index < audio::kTrimConfigs; ++index) {
        const audio::TrimConfig& record = trim.configs[index];
        if (record.kind == audio::TrimConfigKind::kAbsent) {
            continue;
        }
        out->append("<records><type>");
        out->append(std::to_string(index));
        out->append("</type>");
        if (record.kind == audio::TrimConfigKind::kDefault) {
            out->append("</records>");
            continue;
        }
        const bool explicit_record = record.kind == audio::TrimConfigKind::kExplicit;
        const double centre = explicit_record ? record.centre : 0.0;
        const double surround = explicit_record ? record.surround : 0.0;
        const double height = explicit_record ? record.height : 0.0;
        const double overhead = explicit_record ? record.balance_overhead : 0.0;
        const double listener = explicit_record ? record.balance_listener : 0.0;
        out->append("<centerTrim>" + pynum::format_fixed(centre, 6) + "</centerTrim>");
        out->append("<surroundTrim>" + pynum::format_fixed(surround, 6) + "</surroundTrim>");
        out->append("<heightTrim>" + pynum::format_fixed(height, 6) + "</heightTrim>");
        out->append("<balanceOverhead>" + pynum::format_fixed(overhead, 6) +
                    "</balanceOverhead>");
        out->append("<balanceListener>" + pynum::format_fixed(listener, 6) +
                    "</balanceListener>");
        out->append("</records>");
    }
    out->append("</DolbyTrimModeSetup>");
}

void append_atmos_master_block(const audio::ProgramTrim& trim, std::string* out) {
    const std::string warp = std::to_string(trim_warp_mode(&trim));
    out->append("<DolbyAtmosMasterFile><DolbyMasterContentInfo><render_warp_mode>");
    out->append(warp);
    out->append("</render_warp_mode></DolbyMasterContentInfo>");
    append_trim_records(trim, out);
    out->append("<DolbyWarpMode>");
    out->append(warp);
    out->append("</DolbyWarpMode></DolbyAtmosMasterFile>");
}

}  // namespace

std::string ts(double seconds) {
    long long whole = static_cast<long long>(seconds);
    long long fraction = pynum::py_round((seconds - static_cast<double>(whole)) * 100000.0);
    if (fraction >= 100000) {
        whole += 1;
        fraction = 0;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%02lld:%02lld:%02lld.%05lld", whole / 3600,
                  (whole % 3600) / 60, whole % 60, fraction);
    return std::string(buffer);
}

std::string build_chna(const MasterLayout& layout) {
    const auto& bed = layout.bed;
    std::string out;
    put_u16(&out, static_cast<std::uint16_t>(layout.tracks()));
    put_u16(&out, static_cast<std::uint16_t>(layout.tracks()));
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        put_u16(&out, static_cast<std::uint16_t>(i + 1));
        out += "ATU_" + hex8(i + 1);
        out += "AT_0001" + hex4(0x1001 + i) + "_01";
        out += "AP_00011001";
        out.push_back('\0');
    }
    for (std::uint32_t i = 0; i < layout.objects.size(); ++i) {
        put_u16(&out, static_cast<std::uint16_t>(bed.object_track(i) + 1));
        out += "ATU_" + hex8(bed.object_track(i) + 1);
        out += "AT_0003" + hex4(0x1001 + i) + "_01";
        out += "AP_0003" + hex4(0x1001 + i);
        out.push_back('\0');
    }
    return out;
}

Status build_dbmd(const MasterLayout& master, BinauralMode mode, std::string* out,
                  const audio::ProgramTrim* trim) {
    if (out == nullptr) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput, "null output");
    }
    const auto track_count = master.tracks();
    const std::uint32_t mode_value = static_cast<std::uint32_t>(mode);
    if (mode_value > 4u) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kOutput,
                            "invalid JOC binaural render mode");
    }
    out->clear();
    put_u32(out, 0x01000006u);

    std::string segment7(96, '\0');
    segment7[1] = static_cast<char>(0x47);
    segment7[5] = static_cast<char>(0x60);
    segment7[8] = static_cast<char>(0x24);
    segment7[9] = static_cast<char>(0x24);
    out->push_back(7);
    put_u16(out, 96);
    out->append(segment7);
    out->push_back(static_cast<char>(checksum(segment7)));

    std::string segment9(248, '\0');
    // Both the creator and renderer occupy a 32-byte, zero-padded field.
    constexpr char tool[] = DEKOPHONY_PRODUCT_NAME;
    static_assert(sizeof(tool) <= 32);
    std::memcpy(segment9.data(), tool, sizeof(tool));
    std::memcpy(segment9.data() + 32, tool, sizeof(tool));
    segment9[96] = 2;
    segment9[97] = 1;
    segment9[98] = 0;
    segment9[103] = 0x03;
    segment9[106] = 0x01;
    segment9[111] = 0x22;
    segment9[112] = static_cast<char>(0xFF);
    // at[152]: the low three bits are the warp code, the other bits belong to
    // the template's packed fields.
    segment9[152] = static_cast<char>(
        (static_cast<unsigned char>(segment9[152]) & 0xF8u) | trim_warp_mode(trim));
    out->push_back(9);
    put_u16(out, 248);
    out->append(segment9);
    out->push_back(static_cast<char>(checksum(segment9)));

    // Retain the existing template padding, but never let it overlap either
    // per-track array. At 126..128 tracks the mode array extends past it.
    constexpr std::size_t template_bytes = 5u + 262u;
    constexpr std::size_t trim_start = 7;
    constexpr std::size_t trim_bytes = 15;
    const std::size_t track_modes = trim_start + audio::kTrimConfigs * trim_bytes + track_count;
    const auto modes_end = track_modes + track_count;
    std::string segment10(std::max(template_bytes + track_count, modes_end), '\0');
    const std::uint32_t sync = 0xF8726FBDu;
    std::memcpy(&segment10[0], &sync, 4);
    segment10[4] = static_cast<char>(track_count);
    for (std::size_t i = std::max(template_bytes, modes_end); i < segment10.size(); ++i) {
        segment10[i] = static_cast<char>(0x84);
    }
    // Nine 15-byte configuration trims start at byte 7; the first byte of each
    // carries the auto-trim flag in bit 0 (1 = automatic, 0 = manual).  A
    // configuration without an explicit record stays automatic, so a freshly
    // rendered master opens with automatic trims in the renderer.
    for (std::size_t layout = 0; layout < static_cast<std::size_t>(audio::kTrimConfigs);
         ++layout) {
        const std::size_t base = trim_start + trim_bytes * layout;
        const audio::TrimConfig* record =
            trim != nullptr ? &trim->configs[layout] : nullptr;
        const bool manual = record != nullptr &&
                            (record->kind == audio::TrimConfigKind::kExplicit ||
                             record->kind == audio::TrimConfigKind::kDisabled);
        if (!manual) {
            segment10[base] =
                static_cast<char>(static_cast<unsigned char>(segment10[base]) | 0x01u);
            continue;
        }
        segment10[base] = static_cast<char>(static_cast<unsigned char>(segment10[base]) & 0xFEu);
        const bool explicit_record = record->kind == audio::TrimConfigKind::kExplicit;
        const double levels[3] = {explicit_record ? record->centre : 0.0,
                                  explicit_record ? record->surround : 0.0,
                                  explicit_record ? record->height : 0.0};
        for (std::size_t index = 0; index < 3; ++index) {
            const float stored = static_cast<float>(levels[index]);
            std::memcpy(&segment10[base + 1u + 4u * index], &stored, sizeof(stored));
        }
        const double overhead = explicit_record ? record->balance_overhead : 0.0;
        const double listener = explicit_record ? record->balance_listener : 0.0;
        segment10[base + 13u] = static_cast<char>(balance_byte(overhead));
        segment10[base + 14u] = static_cast<char>(balance_byte(listener));
    }
    for (std::uint32_t i = 0; i < track_count; ++i) {
        const auto value = i < master.bed.count ? master.bed.binaural_mode(i, mode)
                                                : master.objects[i - master.bed.count].mode;
        segment10[track_modes + i] = static_cast<char>(value);
    }
    out->push_back(10);
    put_u16(out, static_cast<std::uint16_t>(segment10.size()));
    out->append(segment10);
    out->push_back(static_cast<char>(checksum(segment10)));
    out->append("\0\0", 2);
    return Status::success();
}

std::string build_axml(const std::vector<Track>& sources, double duration_sec, std::uint32_t rate,
                       const MasterLayout& layout, const audio::ProgramTrim* trim) {
    const auto& tracks = layout.objects;
    const auto& bed = layout.bed;
    const double scale = static_cast<double>(rate);
    std::string out;
    out.reserve(64u * 1024u);
    const std::string duration_ts = ts(duration_sec);

    out += "<?xml version=\"1.0\" encoding=\"utf-8\"?>";
    out += "<ebuCoreMain xsi:schemaLocation=\"urn:ebu:metadata-schema:ebuCore_2016 ebucore.xsd\" "
           "lang=\"en\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
           "xmlns=\"urn:ebu:metadata-schema:ebuCore_2016\">";
    out += "<coreMetadata><format><audioFormatExtended>";
    out += "<audioProgramme audioProgrammeID=\"APR_1001\" audioProgrammeName=\"Atmos_Master\" "
           "start=\"" +
           ts(0.0) + "\" end=\"" + duration_ts + "\">";
    out += "<audioContentIDRef>ACO_1001</audioContentIDRef>";
    if (!tracks.empty()) { out += "<audioContentIDRef>ACO_1002</audioContentIDRef>"; }
    out += "</audioProgramme>";
    out += "<audioContent audioContentID=\"ACO_1001\" "
           "audioContentName=\"EAC3JOC_Master_Content\">";
    out += "<audioObjectIDRef>AO_1001</audioObjectIDRef>";
    out += "<dialogue mixedContentKind=\"0\">2</dialogue>";
    out += "</audioContent>";
    if (!tracks.empty()) {
        out += "<audioContent audioContentID=\"ACO_1002\" audioContentName=\"Objects\">";
        for (std::uint32_t i = 0; i < tracks.size(); ++i) {
            out += "<audioObjectIDRef>AO_" + hex4(0x1001 + bed.object_track(i)) + "</audioObjectIDRef>";
        }
        out += "<dialogue mixedContentKind=\"0\">2</dialogue>";
        out += "</audioContent>";
    }
    out += "<audioObject audioObjectID=\"AO_1001\" audioObjectName=\"Bed\" start=\"" + ts(0.0) +
           "\" duration=\"" + duration_ts + "\">";
    out += "<audioPackFormatIDRef>AP_00011001</audioPackFormatIDRef>";
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioTrackUIDRef>ATU_" + hex8(i + 1) + "</audioTrackUIDRef>";
    }
    out += "</audioObject>";
    for (std::uint32_t i = 0; i < tracks.size(); ++i) {
        out += "<audioObject audioObjectID=\"AO_" + hex4(0x1001 + bed.object_track(i)) +
               "\" audioObjectName=\"Audio Object " + std::to_string(i + 1) + "\" start=\"" +
               ts(0.0) + "\" duration=\"" + duration_ts + "\">";
        out += "<audioPackFormatIDRef>AP_0003" + hex4(0x1001 + i) + "</audioPackFormatIDRef>";
        out += "<audioTrackUIDRef>ATU_" + hex8(bed.object_track(i) + 1) + "</audioTrackUIDRef>";
        out += "</audioObject>";
    }
    out += "<audioPackFormat audioPackFormatID=\"AP_00011001\" "
           "audioPackFormatName=\"EAC3JOCBedPack\" typeDefinition=\"DirectSpeakers\" "
           "typeLabel=\"0001\">";
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioChannelFormatIDRef>AC_0001" + hex4(0x1001 + i) +
               "</audioChannelFormatIDRef>";
    }
    out += "</audioPackFormat>";
    for (std::uint32_t i = 0; i < tracks.size(); ++i) {
        out += "<audioPackFormat audioPackFormatID=\"AP_0003" + hex4(0x1001 + i) +
               "\" audioPackFormatName=\"JOC_Object_" + std::to_string(i + 1) +
               "\" typeDefinition=\"Objects\" typeLabel=\"0003\">";
        out += "<audioChannelFormatIDRef>AC_0003" + hex4(0x1001 + i) +
               "</audioChannelFormatIDRef>";
        out += "</audioPackFormat>";
    }
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioChannelFormat audioChannelFormatID=\"AC_0001" + hex4(0x1001 + i) +
               "\" audioChannelFormatName=\"" + bed[i].adm_name +
               "\" typeDefinition=\"DirectSpeakers\" typeLabel=\"0001\">";
        out += "<audioBlockFormat audioBlockFormatID=\"AB_0001" + hex4(0x1001 + i) +
               "_00000001\">";
        out += "<cartesian>1</cartesian>";
        out += "<position coordinate=\"X\">" + pynum::format_fixed(bed[i].xyz[0], 10) +
               "</position>";
        out += "<position coordinate=\"Y\">" + pynum::format_fixed(bed[i].xyz[1], 10) +
               "</position>";
        if (bed[i].xyz[2] != 0.0) {
            out += "<position coordinate=\"Z\">" + pynum::format_fixed(bed[i].xyz[2], 10) +
                   "</position>";
        }
        out += std::string("<speakerLabel>RC_") + bed[i].label + "</speakerLabel>";
        out += "</audioBlockFormat>";
        out += "</audioChannelFormat>";
    }
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const Track& track = sources[tracks[i].source];
        out += "<audioChannelFormat audioChannelFormatID=\"AC_0003" +
               hex4(0x1001 + static_cast<std::uint32_t>(i)) + "\" audioChannelFormatName=\"" +
               "JOC_Object_" + std::to_string(i + 1) + "\" typeDefinition=\"Objects\" typeLabel=\"0003\">";
        for (std::size_t k = 0; k < track.blocks.size(); ++k) {
            const Keyframe& block = track.blocks[k];
            out += "<audioBlockFormat audioBlockFormatID=\"AB_0003" +
                   hex4(0x1001 + static_cast<std::uint32_t>(i)) + "_" +
                   hex8(static_cast<std::uint32_t>(k + 1)) + "\" rtime=\"" +
                   ts(static_cast<double>(block.rtime_samples) / scale) + "\" duration=\"" +
                   ts(static_cast<double>(block.duration_samples) / scale) + "\">";
            out += "<cartesian>1</cartesian>";
            out += "<position coordinate=\"X\">" + pynum::format_fixed(block.x, 10) + "</position>";
            out += "<position coordinate=\"Y\">" + pynum::format_fixed(block.y, 10) + "</position>";
            if (block.z != 0.0) {
                out += "<position coordinate=\"Z\">" + pynum::format_fixed(block.z, 10) +
                       "</position>";
            }
            const ObjectMetadata& meta = block.meta;
            if (meta.size[0] > 0.0 || meta.size[1] > 0.0 || meta.size[2] > 0.0) {
                out += "<width>" + pynum::format_fixed(meta.size[0], 6) + "</width>";
                out += "<height>" + pynum::format_fixed(meta.size[2], 6) + "</height>";
                out += "<depth>" + pynum::format_fixed(meta.size[1], 6) + "</depth>";
            }
            if (std::fabs(meta.gain - 1.0) > 1e-9) {
                out += "<gain gainUnit=\"linear\">" + pynum::format_fixed(meta.gain, 6) +
                       "</gain>";
            }
            if (meta.divergence > 0.0) {
                out += "<objectDivergence positionRange=\"" +
                       pynum::format_fixed(meta.divergence, 6) + "\"/>";
            }
            out += "<jumpPosition interpolationLength=\"" +
                   pynum::format_fixed(static_cast<double>(block.interpolation_samples) / scale,
                                       5) +
                   "\">1</jumpPosition>";
            out += "</audioBlockFormat>";
        }
        out += "</audioChannelFormat>";
    }
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioTrackUID UID=\"ATU_" + hex8(i + 1) +
               "\" bitDepth=\"24\" sampleRate=\"48000\">";
        out += "<audioTrackFormatIDRef>AT_0001" + hex4(0x1001 + i) + "_01</audioTrackFormatIDRef>";
        out += "<audioPackFormatIDRef>AP_00011001</audioPackFormatIDRef>";
        out += "</audioTrackUID>";
    }
    for (std::uint32_t i = 0; i < tracks.size(); ++i) {
        out += "<audioTrackUID UID=\"ATU_" + hex8(bed.object_track(i) + 1) +
               "\" bitDepth=\"24\" sampleRate=\"48000\">";
        out += "<audioTrackFormatIDRef>AT_0003" + hex4(0x1001 + i) + "_01</audioTrackFormatIDRef>";
        out += "<audioPackFormatIDRef>AP_0003" + hex4(0x1001 + i) + "</audioPackFormatIDRef>";
        out += "</audioTrackUID>";
    }
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioTrackFormat audioTrackFormatID=\"AT_0001" + hex4(0x1001 + i) +
               "_01\" audioTrackFormatName=\"PCM_" + bed[i].adm_name +
               "\" formatDefinition=\"PCM\" formatLabel=\"0001\">";
        out += "<audioStreamFormatIDRef>AS_0001" + hex4(0x1001 + i) +
               "</audioStreamFormatIDRef>";
        out += "</audioTrackFormat>";
    }
    for (std::uint32_t i = 0; i < tracks.size(); ++i) {
        out += "<audioTrackFormat audioTrackFormatID=\"AT_0003" + hex4(0x1001 + i) +
               "_01\" audioTrackFormatName=\"PCM_JOC_Object_" + std::to_string(i + 1) +
               "\" formatDefinition=\"PCM\" formatLabel=\"0001\">";
        out += "<audioStreamFormatIDRef>AS_0003" + hex4(0x1001 + i) +
               "</audioStreamFormatIDRef>";
        out += "</audioTrackFormat>";
    }
    for (std::uint32_t i = 0; i < bed.count; ++i) {
        out += "<audioStreamFormat audioStreamFormatID=\"AS_0001" + hex4(0x1001 + i) +
               "\" audioStreamFormatName=\"PCM_" + bed[i].adm_name +
               "\" formatDefinition=\"PCM\" formatLabel=\"0001\">";
        out += "<audioChannelFormatIDRef>AC_0001" + hex4(0x1001 + i) +
               "</audioChannelFormatIDRef>";
        out += "<audioPackFormatIDRef>AP_00011001</audioPackFormatIDRef>";
        out += "<audioTrackFormatIDRef>AT_0001" + hex4(0x1001 + i) +
               "_01</audioTrackFormatIDRef>";
        out += "</audioStreamFormat>";
    }
    for (std::uint32_t i = 0; i < tracks.size(); ++i) {
        out += "<audioStreamFormat audioStreamFormatID=\"AS_0003" + hex4(0x1001 + i) +
               "\" audioStreamFormatName=\"PCM_JOC_Object_" + std::to_string(i + 1) +
               "\" formatDefinition=\"PCM\" formatLabel=\"0001\">";
        out += "<audioChannelFormatIDRef>AC_0003" + hex4(0x1001 + i) +
               "</audioChannelFormatIDRef>";
        out += "<audioPackFormatIDRef>AP_0003" + hex4(0x1001 + i) + "</audioPackFormatIDRef>";
        out += "<audioTrackFormatIDRef>AT_0003" + hex4(0x1001 + i) +
               "_01</audioTrackFormatIDRef>";
        out += "</audioStreamFormat>";
    }
    if (trim != nullptr) {
        append_atmos_master_block(*trim, &out);
    }
    out += "</audioFormatExtended></format></coreMetadata>";
    out += "</ebuCoreMain>";
    return out;
}

}  // namespace dekophony::atmos::adm
