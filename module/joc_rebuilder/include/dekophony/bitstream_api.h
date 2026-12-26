#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "dekophony/status.h"
#include "dekophony_core.h"

namespace dekophony::emdf {
struct Container;
struct Payload;
}

// Bridge for the bitstream verification functions in dekophony_core.h. The C adapter
// passes nullptr for the optional symbol trace, whose layout stays in the parser.
namespace dekophony::joc {

struct FrameSymbols;

Status parse_id14(const std::uint8_t* payload, std::size_t payload_size, dekophony_frame_params* out,
                  FrameSymbols* symbols);

Status parse_eac3_frame(const std::uint8_t* frame, std::size_t frame_size, dekophony_frame_params* out,
                        emdf::Container* container, FrameSymbols* symbols);

Status extract_eac3_payload(const std::uint8_t* frame, std::size_t size, const emdf::Payload& entry,
                            std::vector<std::uint8_t>* bytes);

Status check_id14_padding(const std::uint8_t* payload, std::size_t payload_size,
                          std::uint32_t* out_trailing_bits);

}  // namespace dekophony::joc
