
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "dekophony_core.h"
#include "dekophony/status.h"

namespace dekophony::emdf {

inline constexpr std::uint16_t kSyncword = 0x5838;
inline constexpr std::size_t kMaxPayloads = DEKOPHONY_MAX_EMDF_PAYLOADS;

// Physical bit ranges in transmission order. An empty fragment list denotes
// the usual contiguous range at the reported start bit.
struct Fragment {
    std::size_t start_bit, bits;
};

struct Payload {
    std::uint8_t id = 0;
    std::uint32_t sample_offset = 0;  // EMDF outer smpoffst: variable_bits(11)
    std::size_t bit_offset = 0;  // MSB-first bit position of the payload bytes
    std::size_t size = 0;        // payload byte count
    // Optional payload group identifier carried by the container.
    std::uint8_t group_id = 0;
    std::uint8_t has_group_id = 0;
    std::vector<Fragment> fragments;
};

struct Container {
    std::size_t start_bit = 0;
    std::size_t raw_size = 0;
    std::size_t payload_count = 0;
    Payload payloads[kMaxPayloads] = {};
    std::vector<Fragment> fragments;

    const Payload* find(std::uint8_t id) const {
        for (std::size_t i = 0; i < payload_count; ++i) {
            if (payloads[i].id == id) {
                return &payloads[i];
            }
        }
        return nullptr;
    }
};

Status parse_at(const std::uint8_t* data, std::size_t size, std::size_t start_bit, Container* out);

// The syncword begins at the first fragment. Offsets in the returned
// directory always refer to the original buffer, not a temporary copy.
Status parse_fragments(const std::uint8_t* data, std::size_t size,
                       std::span<const Fragment> fragments, Container* out);

// All candidate 0x5838 bit offsets over the eight alignments, ascending.
void marker_offsets(const std::uint8_t* data, std::size_t size, std::vector<std::size_t>* out);

// Extract the container's bytes exactly as the bit reader sees them (identical
// to a memcpy for byte-aligned containers).
void extract_container_bytes(const std::uint8_t* data, std::size_t size, const Container& container,
                             std::vector<std::uint8_t>* out);

// Extract one payload's bytes with the same MSB-first semantics.
Status extract_payload_bytes(const std::uint8_t* data, std::size_t size, const Payload& payload,
                             std::vector<std::uint8_t>* out);

}  // namespace dekophony::emdf
