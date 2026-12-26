#include "emdf_parser.h"
#include "variable_bits.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

int failures = 0;
#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); ++failures; return; \
} } while (false)

// Writes MSB-first bits; used only to build test vectors.
class BitWriter {
public:
    void write(std::uint32_t value, unsigned count) {
        for (unsigned i = count; i-- > 0;) {
            const std::uint8_t bit = static_cast<std::uint8_t>((value >> i) & 1u);
            if (used_ == 0) {
                bytes_.push_back(0);
            }
            bytes_.back() |= static_cast<std::uint8_t>(bit << (7u - used_));
            used_ = (used_ + 1u) % 8u;
        }
    }
    const std::vector<std::uint8_t>& bytes() const { return bytes_; }

private:
    std::vector<std::uint8_t> bytes_;
    unsigned used_ = 0;
};

void test_variable_bits() {
    // 300 with width 8 is two groups: 0 (continue) then 44 (stop).
    BitWriter writer;
    writer.write(0, 8);
    writer.write(1, 1);
    writer.write(44, 8);
    writer.write(0, 1);
    dekophony::bits::BitReader reader(writer.bytes().data(), writer.bytes().size());
    std::uint32_t value = 0;
    CHECK(dekophony::emdf::variable_bits(reader, 8, 8, &value));
    CHECK(value == 300);

    // Eight continuation groups exceed the limit and must fail, not loop.
    BitWriter endless;
    for (int group = 0; group < 8; ++group) {
        endless.write(0, 8);
        endless.write(1, 1);
    }
    dekophony::bits::BitReader endless_reader(endless.bytes().data(), endless.bytes().size());
    CHECK(!dekophony::emdf::variable_bits(endless_reader, 8, 8, &value));
    CHECK(endless_reader.error() == DEKOPHONY_ERR_EMDF_SYNTAX);
}

// A container with a single, non-JOC payload at an arbitrary bit offset.
void test_container(unsigned shift) {
    BitWriter writer;
    writer.write(0, shift);
    writer.write(0x5838, 16);
    writer.write(6, 16);  // body length in bytes
    writer.write(0, 5);  // version and key
    writer.write(3, 5);  // payload ID
    writer.write(1, 5);  // no offset, duration, group or codec data, discard unknown
    writer.write(2, 8);
    writer.write(0, 1);  // end of size
    writer.write(0xA51F, 16);
    writer.write(0, 5);  // payload ID terminator
    writer.write(0, 3);  // padding

    const auto& bytes = writer.bytes();
    std::vector<std::size_t> offsets;
    dekophony::emdf::marker_offsets(bytes.data(), bytes.size(), &offsets);
    CHECK(offsets.size() == 1 && offsets[0] == shift);
    dekophony::emdf::Container container;
    CHECK(dekophony::emdf::parse_at(bytes.data(), bytes.size(), shift, &container).ok());
    CHECK(container.start_bit == shift && container.raw_size == 10);
    CHECK(container.payload_count == 1 && container.find(3) != nullptr);
    const auto& payload = *container.find(3);
    CHECK(payload.bit_offset == shift + 56 && payload.size == 2);
    std::vector<std::uint8_t> output;
    CHECK(dekophony::emdf::extract_payload_bytes(bytes.data(), bytes.size(), payload, &output).ok());
    CHECK((output == std::vector<std::uint8_t>{0xA5, 0x1F}));
    dekophony::emdf::extract_container_bytes(bytes.data(), bytes.size(), container, &output);
    CHECK(output.size() == 10 && output[0] == 0x58 && output[1] == 0x38 && output[7] == 0xA5);
    CHECK(!dekophony::emdf::parse_at(bytes.data(), bytes.size() - 1, shift, &container).ok());

    // Move the last 21 bits, splitting the first payload byte after bit 3.
    // The gap is unrelated data and must not affect the payload or its offset.
    BitWriter split;
    split.write(0, shift);
    for (unsigned i = 0; i < 80; ++i) {
        if (i == 59) { split.write(0x1fff, 13); }
        const auto bit = i + shift;
        split.write((bytes[bit / 8] >> (7 - bit % 8)) & 1, 1);
    }
    const auto& source = split.bytes();
    dekophony::emdf::Fragment parts[] = {{shift, 59}, {shift + 72, 21}};
    CHECK(dekophony::emdf::parse_fragments(source.data(), source.size(), parts, &container).ok());
    CHECK(container.start_bit == shift && container.raw_size == 10 && container.find(3));
    CHECK(container.find(3)->bit_offset == shift + 56);
    CHECK(dekophony::emdf::extract_payload_bytes(source.data(), source.size(), *container.find(3), &output).ok());
    CHECK((output == std::vector<std::uint8_t>{0xA5, 0x1F}));
    CHECK(!dekophony::emdf::parse_fragments(source.data(), source.size() - 1, parts, &container).ok());
    parts[1].start_bit = shift + 58;
    CHECK(!dekophony::emdf::parse_fragments(source.data(), source.size(), parts, &container).ok());
}

}  // namespace

int main() {
    test_variable_bits();
    for (unsigned shift = 0; shift < 8; ++shift) { test_container(shift); }
    return failures == 0 ? 0 : 1;
}
