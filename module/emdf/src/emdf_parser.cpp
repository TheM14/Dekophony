#include "emdf_parser.h"

#include <algorithm>
#include <string>
#include <utility>

#include "foundation/stages.h"
#include "variable_bits.h"

namespace dekophony::emdf {

namespace {

Status syntax_fail(const std::string& message) {
    return Status::fail(DEKOPHONY_ERR_EMDF_SYNTAX, stage::kEmdf, message);
}

Status truncated_fail(const bits::BitReader& reader) {
    return Status::fail(DEKOPHONY_ERR_BITSTREAM_TRUNCATED, stage::kEmdf,
                        std::string("EMDF bitstream truncated: ") + reader.error_message());
}

bool copy_fragments(const std::uint8_t* data, std::size_t size, std::span<const Fragment> fragments,
                    std::vector<std::uint8_t>& out) {
    std::size_t written = 0;
    for (const auto& part : fragments) {
        bits::BitReader reader;
        reader.reset(data, size, part.start_bit);
        if (!reader.can_read(part.bits) || part.bits > out.size() * 8 - written) { return false; }
        // A payload can straddle a field boundary in the middle of a byte.
        for (auto left = part.bits; left;) {
            const auto space = 8 - written % 8;
            const auto n = std::min(space, left);
            out[written / 8] |= static_cast<std::uint8_t>(reader.read(static_cast<unsigned>(n)) << (space - n));
            written += n;
            left -= n;
        }
    }
    return written == out.size() * 8;
}

// Convert a logical range within the joined stream to physical source ranges.
void locate(std::span<const Fragment> source, std::size_t& start, std::size_t length,
            std::vector<Fragment>& parts) {
    auto skip = start;
    for (const auto& part : source) {
        if (skip >= part.bits) {
            skip -= part.bits;
            continue;
        }
        const auto n = std::min(length, part.bits - skip);
        if (parts.empty()) {
            start = part.start_bit + skip;
            if (n == length) { return; }
        }
        parts.push_back({part.start_bit + skip, n});
        skip = 0;
        length -= n;
        if (!length) { return; }
    }
}

}  // namespace

Status parse_at(const std::uint8_t* data, std::size_t size, std::size_t start_bit, Container* out) {
    if (data == nullptr || out == nullptr) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kEmdf, "null buffer or output");
    }
    if (start_bit + 16u > size * 8u) {
        return syntax_fail("EMDF syncword position beyond buffer");
    }

    bits::BitReader reader;
    reader.reset(data, size, start_bit);

    if (reader.read(16) != kSyncword) {
        return syntax_fail("EMDF syncword mismatch at bit " + std::to_string(start_bit));
    }
    const std::uint32_t body_bytes = reader.read(16);
    const std::size_t body_start_bit = reader.position();
    const std::size_t body_end_bit = body_start_bit + static_cast<std::size_t>(body_bytes) * 8u;
    if (body_end_bit > reader.limit()) {
        return syntax_fail("EMDF container length " + std::to_string(body_bytes) +
                           " exceeds buffer at bit " + std::to_string(start_bit));
    }
    reader.set_limit_bits(body_end_bit);

    std::uint32_t version = reader.read(2);
    if (version == 3u) {
        std::uint32_t extra = 0;
        if (!variable_bits(reader, 2, 8, &extra)) {
            return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                 : syntax_fail(reader.error_message());
        }
        version += extra;
    }
    std::uint32_t key_id = reader.read(3);
    if (key_id == 7u) {
        std::uint32_t extra = 0;
        if (!variable_bits(reader, 3, 8, &extra)) {
            return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                 : syntax_fail(reader.error_message());
        }
        key_id += extra;
    }
    if (reader.failed()) {
        return truncated_fail(reader);
    }
    // TS 103 420 JOC uses version 0 / key_id 0; the strict check also rejects
    // false 0x5838 markers that happen to sit inside audio data.
    if (version != 0u || key_id != 0u) {
        return syntax_fail("unsupported EMDF version/key_id " + std::to_string(version) + "/" +
                           std::to_string(key_id));
    }

    Container container;
    container.start_bit = start_bit;
    bool terminated = false;

    while (reader.position() + 5u <= body_end_bit) {
        std::uint32_t payload_id = reader.read(5);
        if (reader.failed()) {
            return truncated_fail(reader);
        }
        if (payload_id == 0u) {
            terminated = true;
            break;
        }
        if (payload_id == 0x1Fu) {
            std::uint32_t extra = 0;
            if (!variable_bits(reader, 5, 8, &extra)) {
                return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                     : syntax_fail(reader.error_message());
            }
            payload_id += extra;
        }
        for (std::size_t i = 0; i < container.payload_count; ++i) {
            if (container.payloads[i].id == static_cast<std::uint8_t>(payload_id)) {
                return syntax_fail("duplicate EMDF payload id " + std::to_string(payload_id));
            }
        }
        if (container.payload_count >= kMaxPayloads) {
            return syntax_fail("EMDF payload count exceeds " + std::to_string(kMaxPayloads));
        }

        const std::uint32_t has_sample_offset = reader.read(1);
        std::uint32_t sample_offset = 0;
        if (has_sample_offset != 0u) {
            std::uint32_t value = 0;
            if (!variable_bits(reader, 11, 8, &value)) {
                return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED
                           ? truncated_fail(reader)
                           : syntax_fail(reader.error_message());
            }
            sample_offset = value;
        }
        if (reader.read(1) != 0u) {
            std::uint32_t ignored = 0;
            if (!variable_bits(reader, 11, 8, &ignored)) {
                return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                     : syntax_fail(reader.error_message());
            }
        }
        std::uint8_t group_id = 0;
        std::uint8_t has_group_id = 0;
        if (reader.read(1) != 0u) {
            std::uint32_t value = 0;
            if (!variable_bits(reader, 2, 8, &value)) {
                return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                     : syntax_fail(reader.error_message());
            }
            group_id = static_cast<std::uint8_t>(value);
            has_group_id = 1;
        }
        if (reader.read(1) != 0u) {
            if (!reader.skip(8)) {
                return truncated_fail(reader);
            }
        }
        if (reader.read(1) == 0u) {
            bool frame_aligned = false;
            if (has_sample_offset == 0u) {
                frame_aligned = reader.read(1) != 0u;
                if (frame_aligned) {
                    if (!reader.skip(2)) {
                        return truncated_fail(reader);
                    }
                }
            }
            if (has_sample_offset != 0u || frame_aligned) {
                if (!reader.skip(7)) {
                    return truncated_fail(reader);
                }
            }
        }
        if (reader.failed()) {
            return truncated_fail(reader);
        }

        std::uint32_t payload_bytes = 0;
        if (!variable_bits(reader, 8, 8, &payload_bytes)) {
            return reader.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED ? truncated_fail(reader)
                                                                 : syntax_fail(reader.error_message());
        }
        const std::size_t payload_bits = static_cast<std::size_t>(payload_bytes) * 8u;
        if (reader.position() + payload_bits > body_end_bit) {
            return syntax_fail("EMDF payload id " + std::to_string(payload_id) +
                               " extends past container body (size " + std::to_string(payload_bytes) +
                               " at bit " + std::to_string(reader.position()) + ")");
        }

        Payload& entry = container.payloads[container.payload_count++];
        entry.id = static_cast<std::uint8_t>(payload_id);
        entry.sample_offset = sample_offset;
        entry.group_id = group_id;
        entry.has_group_id = has_group_id;
        entry.bit_offset = reader.position();
        entry.size = payload_bytes;

        if (!reader.skip(payload_bits)) {
            return truncated_fail(reader);
        }
    }

    if (!terminated) {
        return syntax_fail("EMDF container has no payload id 0 terminator");
    }
    container.raw_size = 4u + static_cast<std::size_t>(body_bytes);
    *out = std::move(container);
    return Status::success();
}

Status parse_fragments(const std::uint8_t* data, std::size_t size,
                       std::span<const Fragment> fragments, Container* out) {
    if (!data || !out || fragments.empty()) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kEmdf, "missing EMDF fragments or output");
    }
    constexpr std::size_t max_bits = (4u + 65535u) * 8u; // sync, 16-bit length and body
    std::size_t total = 0, end = 0;
    for (const auto& part : fragments) {
        if (!part.bits || part.start_bit < end || part.start_bit > size * 8 ||
            part.bits > size * 8 - part.start_bit || part.bits > max_bits - total) {
            return syntax_fail("invalid EMDF fragment range");
        }
        end = part.start_bit + part.bits;
        total += part.bits;
    }
    if (total % 8) { return syntax_fail("incomplete EMDF byte"); }
    std::vector<std::uint8_t> joined(total / 8);
    if (!copy_fragments(data, size, fragments, joined)) { return syntax_fail("invalid EMDF fragment range"); }
    Container c;
    const auto status = parse_at(joined.data(), joined.size(), 0, &c);
    if (!status.ok()) { return status; }
    locate(fragments, c.start_bit, c.raw_size * 8, c.fragments);
    for (std::size_t i = 0; i < c.payload_count; ++i) {
        auto& p = c.payloads[i];
        locate(fragments, p.bit_offset, p.size * 8, p.fragments);
    }
    *out = std::move(c);
    return Status::success();
}

void marker_offsets(const std::uint8_t* data, std::size_t size, std::vector<std::size_t>* out) {
    out->clear();
    if (data == nullptr || size < 4u) {
        return;
    }
    // Eight global bit alignments.  For shift != 0 the reference builds an
    // (n-1)-byte shifted view and only scans pairs inside it, which is what the
    // bounds below reproduce exactly.
    for (std::size_t shift = 0; shift < 8u; ++shift) {
        const std::size_t aligned_byte_count = (shift == 0u) ? size : (size - 1u);
        auto aligned_byte = [&](std::size_t index) -> std::uint8_t {
            if (shift == 0u) {
                return data[index];
            }
            const std::uint16_t high = static_cast<std::uint16_t>(data[index]) << shift;
            const std::uint16_t low = static_cast<std::uint16_t>(data[index + 1u]) >> (8u - shift);
            return static_cast<std::uint8_t>((high | low) & 0xFFu);
        };
        if (aligned_byte_count < 2u) {
            continue;
        }
        for (std::size_t i = 0; i + 1u < aligned_byte_count; ++i) {
            if (aligned_byte(i) == 0x58u && aligned_byte(i + 1u) == 0x38u) {
                out->push_back(i * 8u + shift);
            }
        }
    }
    std::sort(out->begin(), out->end());
}

void extract_container_bytes(const std::uint8_t* data, std::size_t size, const Container& container,
                             std::vector<std::uint8_t>* out) {
    out->assign(container.raw_size, 0u);
    if (out->empty()) {
        return;
    }
    if (!container.fragments.empty()) {
        if (!copy_fragments(data, size, container.fragments, *out)) { out->clear(); }
        return;
    }
    bits::BitReader reader;
    reader.reset(data, size, container.start_bit);
    reader.read_bytes(out->data(), out->size());
}

Status extract_payload_bytes(const std::uint8_t* data, std::size_t size, const Payload& payload,
                             std::vector<std::uint8_t>* out) {
    if (data == nullptr || out == nullptr) {
        return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, stage::kEmdf, "null buffer or output");
    }
    out->assign(payload.size, 0u);
    if (out->empty()) {
        return Status::success();
    }
    bits::BitReader reader;
    reader.reset(data, size, payload.bit_offset);
    const bool ok = payload.fragments.empty() ? reader.read_bytes(out->data(), out->size())
                                             : copy_fragments(data, size, payload.fragments, *out);
    if (!ok) {
        return Status::fail(DEKOPHONY_ERR_BITSTREAM_TRUNCATED, stage::kEmdf,
                            "payload bytes extend past the syncframe");
    }
    return Status::success();
}

}  // namespace dekophony::emdf
