// Unit tests for the engine's self-contained parts: no test data files, no
// reference implementation, no external framework.  Run with `ctest` or directly.
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "adm_metadata.h"
#include "adm_tracks.h"
#include "cli/multichannel/pcm_resampler.h"
#include "cli/multichannel/wav_pcm.h"
#include "cli/platform.h"
#include "eac3joc_core.h"
#include "foundation/bit_reader.h"
#include "foundation/fs_utf8.h"
#include "foundation/geometry.h"
#include "public_filterbank_tables.h"
#include "rosella_model.h"
#include "bitstream/joc_huffman_tables.h"
#include "bitstream/joc_parser.h"
#include "dekophony/dolby_equal_power_speaker.h"
#include "dekophony_core.h"
#include "foundation/mini_json.h"
#include "foundation/sha256.h"
#include "support/io/inflate.h"
#include "support/io/hdf5.h"
#include "support/io/npy_writer.h"
#include "support/io/npy.h"
#include "support/io/process.h"
#include "task/wav_writer.h"
#include "support/io/zip_reader.h"
#include "oamd_parser.h"
#include "speaker_layout_lookup.h"
#include "speaker_trim.h"
#include "stream/stream.h"
#include "task/task.h"
#include "position_timeline.h"

namespace {

namespace adm = dekophony::atmos::adm;
namespace atmos = dekophony::atmos;
namespace equal_power = dekophony::dolby_equal_power;

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const char* expression, const char* file, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s:%d  %s\n", file, line, expression);
    }
}

#define CHECK(expression) check((expression), #expression, __FILE__, __LINE__)

std::vector<std::uint8_t> from_hex(const char* text) {
    auto digit = [](char c) {
        return static_cast<std::uint8_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    };
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; text[i] != '\0' && text[i + 1] != '\0'; i += 2) {
        out.push_back(static_cast<std::uint8_t>((digit(text[i]) << 4) | digit(text[i + 1])));
    }
    return out;
}

std::string bytes_to_string(const std::vector<std::uint8_t>& bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

ejoc_speaker_controls speaker_controls(std::uint32_t warp, std::uint32_t trim_mode) {
    ejoc_speaker_controls controls{};
    controls.struct_size = sizeof(controls);
    controls.struct_version = EJOC_SPEAKER_CONTROLS_VERSION;
    controls.warp_mode = warp;
    controls.trim_mode = trim_mode;
    return controls;
}

// Gain vector of one object, in standard output-channel order.  The object sits
// at (u, v, z) Q15 and contributes a single unit sample so the value read back
// from sample 0 is the target gain.
std::vector<double> speaker_gains(const equal_power::LayoutInfo& layout,
                                  const ejoc_speaker_controls& controls, std::uint16_t u,
                                  std::uint16_t v, std::uint16_t z,
                                  bool bypass_object = false) {
    std::vector<double> gains(layout.channel_count, 0.0);
    ejoc_speaker_renderer_handle handle =
        ejoc_speaker_renderer_create(layout.speaker_bitfield);
    CHECK(handle != nullptr);
    if (handle == nullptr) {
        return gains;
    }
    std::vector<float> input(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                 DEKOPHONY_OUTPUT_CHANNELS,
                             0.0f);
    input[1] = 1.0f;  // object slot 1, sample 0
    std::uint16_t positions[dekophony::oamd::kObjects][3] = {};
    positions[0][0] = u;
    positions[0][1] = v;
    positions[0][2] = z;
    const std::uint32_t offset = 0;
    const std::uint32_t ramp = 0;
    ejoc_speaker_controls applied = controls;
    if (bypass_object) {
        applied.trim_bypass[1] = 1;
    }
    std::vector<double> output(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                   layout.channel_count,
                               0.0);
    const int result = ejoc_speaker_renderer_process(
        handle, input.data(), EJOC_SPEAKER_BLOCK_SAMPLES, 1, &offset, &ramp,
        &positions[0][0], nullptr, nullptr, nullptr, &applied, output.data());
    CHECK(result == 0);
    for (std::uint32_t channel = 0; channel < layout.channel_count; ++channel) {
        gains[channel] = output[channel];
    }
    ejoc_speaker_renderer_destroy(handle);
    return gains;
}

void check_gains(const std::vector<double>& actual, const std::vector<double>& expected) {
    CHECK(actual.size() == expected.size());
    if (actual.size() != expected.size()) {
        return;
    }
    for (std::size_t channel = 0; channel < actual.size(); ++channel) {
        if (std::fabs(actual[channel] - expected[channel]) > 1e-13) {
            std::printf("  channel %zu actual %.17g expected %.17g\n", channel,
                        actual[channel], expected[channel]);
        }
        CHECK(std::fabs(actual[channel] - expected[channel]) <= 1e-13);
    }
}

void test_sha256() {
    CHECK(dekophony::crypto::sha256_hex("", 0) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(dekophony::crypto::sha256_hex("abc", 3) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char* two_block = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(dekophony::crypto::sha256_hex(two_block, std::strlen(two_block)) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::vector<char> million(1000000, 'a');
    CHECK(dekophony::crypto::sha256_hex(million.data(), million.size()) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // Incremental updates must equal a single-shot hash.
    dekophony::crypto::Sha256 incremental;
    incremental.update("ab", 2);
    incremental.update("c", 1);
    CHECK(incremental.finish_hex() == dekophony::crypto::sha256_hex("abc", 3));

    // Independently computed digests of byte i = i mod 256. Offset the input
    // from an aligned address and split it at every position, including 0.
    alignas(16) std::uint8_t storage[258]{};
    auto* bytes = storage + 1;
    for (unsigned i = 0; i < 257; ++i) { bytes[i] = static_cast<std::uint8_t>(i); }
    constexpr struct {
        std::size_t size;
        const char* digest;
    } cases[] = {
        {55, "463eb28e72f82e0a96c0a4cc53690c571281131f672aa229e0d45ae59b598b59"},
        {56, "da2ae4d6b36748f2a318f23e7ab1dfdf45acdc9d049bd80e59de82a60895f562"},
        {64, "fdeab9acf3710362bd2658cdc9a29e8f9c757fcf9811603a8c447cd1d9151108"},
        {257, "54acfbfedc4d8da40f76f275e1a98f10af8ef1fb9fb39e5a67a00aabcbe6597c"},
    };
    for (const auto& test : cases) {
        for (std::size_t split = 0; split <= test.size; ++split) {
            incremental.reset();
            incremental.update(bytes, split);
            incremental.update(nullptr, 0);
            incremental.update(bytes + split, test.size - split);
            CHECK(incremental.finish_hex() == test.digest);
        }
    }
}

void test_crc32_and_inflate() {
    CHECK(dekophony::io::crc32_of(reinterpret_cast<const std::uint8_t*>("123456789"), 9) == 0xCBF43926u);
    // One stored DEFLATE block: BFINAL=1, BTYPE=00, LEN=3, NLEN=~LEN, "abc".
    const std::uint8_t stored[] = {0x01, 0x03, 0x00, 0xFC, 0xFF, 'a', 'b', 'c'};
    std::vector<std::uint8_t> out;
    CHECK(dekophony::io::inflate_raw(stored, sizeof(stored), &out));
    CHECK(out.size() == 3 && std::memcmp(out.data(), "abc", 3) == 0);
    const std::uint8_t truncated[] = {0x01, 0x10, 0x00, 0xEF, 0xFF, 'a'};
    CHECK(!dekophony::io::inflate_raw(truncated, sizeof(truncated), &out));
}

void test_bit_reader() {
    const std::uint8_t data[] = {0xB2, 0x5D};  // 1011 0010 0101 1101
    dekophony::bits::BitReader reader(data, sizeof(data));
    CHECK(reader.read(3) == 0x5);
    CHECK(reader.read(5) == 0x12);
    CHECK(reader.read(8) == 0x5D);
    CHECK(reader.position() == 16);
    CHECK(!reader.failed());

    dekophony::bits::BitReader short_read(data, 1);
    CHECK(short_read.read(9) == 0);
    CHECK(short_read.failed());
    CHECK(short_read.error() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
    CHECK(short_read.position() == 0);

    dekophony::bits::BitReader limited(data, sizeof(data));
    limited.set_limit_bits(4);
    CHECK(limited.read(4) == 0xB);
    CHECK(limited.read(1) == 0 && limited.failed());
}

void test_build_identifiers() {
    CHECK(dekophony_abi_version() == DEKOPHONY_ABI_VERSION);
    CHECK(dekophony_task_config_size() == sizeof(dekophony_task_config));
    CHECK(std::string(dekophony_version_string()) == DEKOPHONY_VERSION_STRING);
    CHECK(std::string(dekophony_error_name(DEKOPHONY_OK)) == "DEKOPHONY_OK");
    const std::string core = dekophony_build_info();
    const std::string kernel = ejoc_build_info();
    CHECK(core.starts_with(std::string("dekophony_core ") + dekophony_version_string() + " ("));
    CHECK(kernel.starts_with("eac3joc-core abi=" + std::to_string(ejoc_abi_version()) + " "));
}

void test_eac3_frame_bytes() {
    std::vector<std::uint8_t> frame(3072, 0);
    frame[0] = 0x0B;
    frame[1] = 0x77;
    frame[2] = 0x05;
    frame[3] = 0xFF;  // frmsiz words = 1536 -> 3072 bytes
    frame[5] = 0x80;  // bsid (bits 40..44) = 16 marks E-AC-3
    std::size_t size = 0;
    CHECK(dekophony_eac3_frame_bytes(frame.data(), frame.size(), 0, &size) == DEKOPHONY_OK);
    CHECK(size == 3072);
    CHECK(dekophony_eac3_frame_bytes(frame.data(), 100, 0, &size) == DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
    frame[1] = 0x78;
    CHECK(dekophony_eac3_frame_bytes(frame.data(), frame.size(), 0, &size) == DEKOPHONY_ERR_EAC3_SYNCFRAME);
    CHECK(std::strcmp(dekophony_error_stage(DEKOPHONY_ERR_EAC3_SYNCFRAME), "eac3_transport") == 0);

    // bsid <= 8 is AC-3: the frame length comes from fscod/frmsizecod instead.
    std::vector<std::uint8_t> ac3(2560, 0);
    ac3[0] = 0x0B;
    ac3[1] = 0x77;
    ac3[4] = 0x24;  // fscod = 0, frmsizecod = 36 -> 1280 words -> 2560 bytes
    ac3[5] = 0x30;  // bsid = 6
    CHECK(dekophony_eac3_frame_bytes(ac3.data(), ac3.size(), 0, &size) == DEKOPHONY_OK);
    CHECK(size == 2560);
    CHECK(dekophony_eac3_frame_bytes(ac3.data(), ac3.size() - 1, 0, &size) == DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
}

void test_mini_json() {
    const std::string text = R"({"a":1,"b":"x\ny","c":{"d":true},"e":-2.5})";
    std::vector<dekophony::json::Member> members;
    std::string error;
    CHECK(dekophony::json::parse_object(text, &members, &error));
    double number = 0.0;
    CHECK(dekophony::json::as_number(*dekophony::json::find(members, "a"), &number) && number == 1.0);
    CHECK(dekophony::json::as_number(*dekophony::json::find(members, "e"), &number) && number == -2.5);
    std::string value;
    CHECK(dekophony::json::as_string(*dekophony::json::find(members, "b"), &value) && value == "x\ny");
    CHECK(dekophony::json::find(members, "c")->raw == R"({"d":true})");
    std::vector<dekophony::json::Member> duplicate;
    CHECK(!dekophony::json::parse_object(R"({"a":1,"a":2})", &duplicate, &error));
    CHECK(!dekophony::json::parse_object("[1,2]", &duplicate, &error));
}

void test_json_text() {
    // Escaping matches json.dumps(..., ensure_ascii=False): the named escapes,
    // \u00XX for the other control characters, UTF-8 bytes passed through.
    CHECK(dekophony::json::quote("") == "\"\"");
    CHECK(dekophony::json::quote("a\"b\\c") == "\"a\\\"b\\\\c\"");
    CHECK(dekophony::json::quote("x\ny\tz") == "\"x\\ny\\tz\"");
    CHECK(dekophony::json::quote(std::string("\b\f", 2u)) == "\"\\b\\f\"");
    CHECK(dekophony::json::quote("\x01") == "\"\\u0001\"");
    CHECK(dekophony::json::quote("月と私") == "\"月と私\"");

    // Two-space indentation, one member per line, no trailing newline.
    CHECK(dekophony::json::pretty_object({}) == "{}");
    const std::string document = dekophony::json::pretty_object({
        {"status", "0"},
        {"message", dekophony::json::quote("cannot open C:\\out\\a.wav")},
    });
    CHECK(document == "{\n  \"status\": 0,\n  \"message\": "
                      "\"cannot open C:\\\\out\\\\a.wav\"\n}");
    std::vector<dekophony::json::Member> members;
    std::string error;
    CHECK(dekophony::json::parse_object(document, &members, &error));
    std::string message;
    CHECK(dekophony::json::as_string(*dekophony::json::find(members, "message"), &message) &&
          message == "cannot open C:\\out\\a.wav");
}

void test_task_result_json() {
    dekophony_task_result result{};
    result.struct_size = sizeof(result);
    result.status = DEKOPHONY_TASK_FAILED;
    result.error_code = DEKOPHONY_ERR_OUTPUT_OPEN;
    std::snprintf(result.error_stage, sizeof(result.error_stage), "%s", "output");
    // A Windows path and a quote in the message: the document has to stay valid.
    std::snprintf(result.error_message, sizeof(result.error_message), "%s",
                  "cannot write \"C:\\out\\a.wav\"");
    result.output_peak = 1.5;
    result.t_total = 6.355818;
    std::string text;
    CHECK(dekophony::task::result_to_json(result, &text).ok());
    CHECK(text.find("\n  \"error_message\": ") != std::string::npos);
    std::vector<dekophony::json::Member> members;
    std::string error;
    CHECK(dekophony::json::parse_object(text, &members, &error));
    std::string message;
    CHECK(dekophony::json::as_string(*dekophony::json::find(members, "error_message"), &message) &&
          message == "cannot write \"C:\\out\\a.wav\"");
    double number = 0.0;
    CHECK(dekophony::json::as_number(*dekophony::json::find(members, "output_peak"), &number) && number == 1.5);
    CHECK(dekophony::json::as_number(*dekophony::json::find(members, "t_total"), &number) &&
          number == 6.355818);
}

void test_npy() {
    // Build a minimal <f8 (2,) image in memory, padded the way NumPy pads it.
    std::string header = "{'descr': '<f8', 'fortran_order': False, 'shape': (2,), }";
    const std::size_t prefix = 10;  // magic + version + uint16 header length
    while ((prefix + header.size() + 1) % 64 != 0) {
        header.push_back(' ');
    }
    header.push_back('\n');
    std::vector<std::uint8_t> image;
    const char magic[6] = {'\x93', 'N', 'U', 'M', 'P', 'Y'};
    image.insert(image.end(), magic, magic + 6);
    image.push_back(1);
    image.push_back(0);
    image.push_back(static_cast<std::uint8_t>(header.size() & 0xFFu));
    image.push_back(static_cast<std::uint8_t>(header.size() >> 8));
    image.insert(image.end(), header.begin(), header.end());
    const double values[2] = {1.5, -0.25};
    const std::uint8_t* raw = reinterpret_cast<const std::uint8_t*>(values);
    image.insert(image.end(), raw, raw + sizeof(values));

    dekophony::io::NpyArray array;
    std::string error;
    CHECK(dekophony::io::parse_npy(image.data(), image.size(), &array, &error));
    CHECK(array.descr == "<f8");
    CHECK(array.shape.size() == 1 && array.shape[0] == 2);
    CHECK(!array.fortran_order);
    std::vector<double> loaded;
    CHECK(dekophony::io::npy_to_double(array, &loaded, &error));
    CHECK(loaded.size() == 2 && loaded[0] == 1.5 && loaded[1] == -0.25);
}

void test_oamd_and_adm_helpers() {
    CHECK(dekophony::oamd::q_of(0, 62) == 0);
    CHECK(dekophony::oamd::q_of(62, 62) == 32767);
    CHECK(dekophony::oamd::q_of(31, 62) == 16384);
    CHECK(dekophony::oamd::q_of(15, 15) == 32767);

    CHECK(adm::ts(0.0) == "00:00:00.00000");
    CHECK(adm::ts(1.5) == "00:00:01.50000");
    CHECK(adm::ts(3661.25) == "01:01:01.25000");
    // 0.999999 s rounds to the next second, not to 100000 microseconds.
    CHECK(adm::ts(0.999999) == "00:00:01.00000");

    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    dekophony::geometry::q_to_adm_xyz(0, 32767, 0, &x, &y, &z);
    CHECK(x == -1.0 && y == -1.0 && z == 0.0);
    dekophony::geometry::q_to_adm_xyz(32767, 0, 0, &x, &y, &z);
    CHECK(x == 1.0 && y == 1.0 && z == 0.0);
}

atmos::MasterLayout joc_master_layout() {
    atmos::MasterLayout layout{};
    layout.bed = atmos::kBed712;
    for (unsigned i = 0; i < 15; ++i) { layout.objects.push_back({i, atmos::BinauralMode::Mid}); }
    return layout;
}

// DBMD segment 10: the nine configuration trims must default to automatic (bit 0
// of each trim's first byte), and every other field of the block must keep the
// layout the writer has always produced.
void test_dbmd_auto_trim() {
    std::string dbmd;
    CHECK(adm::build_dbmd(joc_master_layout(), atmos::BinauralMode::Mid, &dbmd).ok());

    std::string segment10;
    std::size_t offset = 4;
    while (offset + 2 < dbmd.size() && static_cast<unsigned char>(dbmd[offset]) != 0) {
        const std::size_t size =
            static_cast<std::size_t>(static_cast<unsigned char>(dbmd[offset + 1])) |
            (static_cast<std::size_t>(static_cast<unsigned char>(dbmd[offset + 2])) << 8);
        const std::size_t start = offset + 3;
        CHECK(start + size + 1 <= dbmd.size());
        unsigned sum = static_cast<unsigned>(size);
        for (std::size_t i = 0; i < size; ++i) {
            sum += static_cast<unsigned char>(dbmd[start + i]);
        }
        sum += static_cast<unsigned char>(dbmd[start + size]);
        CHECK((sum & 0xFFu) == 0u);
        if (static_cast<unsigned char>(dbmd[offset]) == 10) {
            segment10 = dbmd.substr(start, size);
        }
        offset = start + size + 1;
    }

    CHECK(segment10.size() == 292);
    CHECK(static_cast<unsigned char>(segment10[0]) == 0xBD);
    CHECK(static_cast<unsigned char>(segment10[1]) == 0x6F);
    CHECK(static_cast<unsigned char>(segment10[2]) == 0x72);
    CHECK(static_cast<unsigned char>(segment10[3]) == 0xF8);
    CHECK(static_cast<unsigned char>(segment10[4]) == 25);
    CHECK(static_cast<unsigned char>(segment10[5]) == 0);
    CHECK(static_cast<unsigned char>(segment10[6]) == 0);

    // Nine 15-byte configuration trims: automatic, payload untouched.
    for (std::size_t layout = 0; layout < 9; ++layout) {
        const std::size_t flag = 7 + 15 * layout;
        CHECK(static_cast<unsigned char>(segment10[flag]) == 0x01);
        for (std::size_t i = 1; i < 15; ++i) {
            CHECK(static_cast<unsigned char>(segment10[flag + i]) == 0);
        }
    }
    // One trim-bypass byte per track stays clear.
    for (std::size_t i = 7 + 9 * 15; i < 7 + 9 * 15 + 25; ++i) {
        CHECK(static_cast<unsigned char>(segment10[i]) == 0);
    }
    // Bed and object tracks use Mid except for the fourth track (LFE).
    for (std::size_t i = 0; i < 25; ++i) {
        const unsigned char expected = i == 3 ? 0x00 : 0x03;
        CHECK(static_cast<unsigned char>(segment10[7 + 9 * 15 + 25 + i]) == expected);
    }
    // Nothing between the mode array and the trailing template fill changed.
    for (std::size_t i = 7 + 9 * 15 + 2 * 25; i < 5 + 262; ++i) {
        CHECK(static_cast<unsigned char>(segment10[i]) == 0);
    }
    for (std::size_t i = 5 + 262; i < segment10.size(); ++i) {
        CHECK(static_cast<unsigned char>(segment10[i]) == 0x84);
    }
}

// OAMD trim element parsing: warp mode, global trim mode, the nine
// configuration records and the per-object bypass flags.  The payloads are
// generated by the reference parser's own bit layout.
void test_oamd_trim_parse() {
    // warp 2, global trim mode 2; config 0 default, 1 disabled, 2 explicit
    // (centre 6 dB, surround -15 dB, height -36 dB, balance +1 / -0.5), the
    // rest default; objects 1 and 5 bypassed.
    const std::vector<std::uint8_t> explicit_payload = from_hex("1f049c8a9f0eff9ffa2000");
    dekophony::oamd::OamdTrim trim;
    bool present = false;
    CHECK(dekophony::oamd::parse_trim(explicit_payload.data(), explicit_payload.size(), &trim,
                                &present)
              .ok());
    CHECK(present);
    CHECK(trim.warp_mode == 2);
    CHECK(trim.global_trim_mode == 2);
    CHECK(trim.object_count == 16);
    CHECK(trim.configs[0].kind == dekophony::oamd::TrimConfigKind::kDefault);
    CHECK(trim.configs[1].kind == dekophony::oamd::TrimConfigKind::kDisabled);
    CHECK(trim.configs[2].kind == dekophony::oamd::TrimConfigKind::kExplicit);
    CHECK(trim.configs[2].presence == 0x1F);
    CHECK(trim.configs[2].centre == 6.0);
    CHECK(trim.configs[2].surround == -15.0);
    CHECK(trim.configs[2].height == -36.0);
    CHECK(trim.configs[2].balance_overhead == 1.0);
    CHECK(trim.configs[2].balance_listener == -0.5);
    CHECK(trim.configs[3].kind == dekophony::oamd::TrimConfigKind::kDefault);
    CHECK(trim.configs[8].kind == dekophony::oamd::TrimConfigKind::kDefault);
    CHECK(trim.disable_per_object[1]);
    CHECK(trim.disable_per_object[5]);
    CHECK(!trim.disable_per_object[0]);
    CHECK(!trim.disable_per_object[2]);

    // warp 1, automatic trim, no configuration records and no bypass table.
    const std::vector<std::uint8_t> auto_payload = from_hex("1f048040");
    CHECK(dekophony::oamd::parse_trim(auto_payload.data(), auto_payload.size(), &trim, &present)
              .ok());
    CHECK(present);
    CHECK(trim.warp_mode == 1);
    CHECK(trim.global_trim_mode == 0);
    for (int index = 0; index < dekophony::oamd::kTrimConfigs; ++index) {
        CHECK(trim.configs[index].kind == dekophony::oamd::TrimConfigKind::kAbsent);
    }
    for (int slot = 0; slot < dekophony::oamd::kMaxSlots; ++slot) {
        CHECK(!trim.disable_per_object[slot]);
    }
}

void test_speaker_trim_parameters() {
    equal_power::LayoutInfo layout51{};
    equal_power::LayoutInfo layout71{};
    equal_power::LayoutInfo layout40{};
    equal_power::LayoutInfo layout20{};
    equal_power::LayoutInfo layout512{};
    equal_power::LayoutInfo layout514{};
    equal_power::LayoutInfo layout714{};
    CHECK(equal_power::layout_by_name("5.1", &layout51));
    CHECK(equal_power::layout_by_name("7.1", &layout71));
    CHECK(equal_power::layout_by_name("4.0", &layout40));
    CHECK(equal_power::layout_by_name("2.0", &layout20));
    CHECK(equal_power::layout_by_name("5.1.2", &layout512));
    CHECK(equal_power::layout_by_name("5.1.4", &layout514));
    CHECK(equal_power::layout_by_name("7.1.4", &layout714));
    CHECK(equal_power::trim_config_index(layout20) == 0);
    CHECK(equal_power::trim_config_index(layout40) == 1);
    CHECK(equal_power::trim_config_index(layout51) == 1);
    CHECK(equal_power::trim_config_index(layout71) == 2);
    CHECK(equal_power::trim_config_index(layout512) == 4);
    CHECK(equal_power::trim_config_index(layout514) == 7);

    ejoc_speaker_controls controls{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout51, &controls).ok());
    CHECK(controls.warp_mode == 0);
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_AUTOMATIC);
    CHECK(equal_power::parameters_from_oamd(nullptr, layout714, &controls).ok());
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_DISABLED);

    dekophony::oamd::OamdTrim trim{};
    trim.warp_mode = 1;
    trim.global_trim_mode = 1;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    CHECK(controls.warp_mode == 1);
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_DISABLED);

    trim = dekophony::oamd::OamdTrim{};
    trim.global_trim_mode = 2;
    trim.configs[1].kind = dekophony::oamd::TrimConfigKind::kDefault;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_AUTOMATIC);
    trim.configs[1].kind = dekophony::oamd::TrimConfigKind::kDisabled;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_DISABLED);

    trim.configs[1].kind = dekophony::oamd::TrimConfigKind::kExplicit;
    trim.configs[1].centre = 1.5;
    trim.configs[1].surround = 3.0;
    trim.configs[1].height = -6.0;
    trim.configs[1].balance_listener = -0.5;
    trim.configs[1].balance_overhead = 0.25;
    trim.disable_per_object[1] = true;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_EXPLICIT);
    CHECK(controls.centre_db == 1.5);
    CHECK(controls.surround_db == 0.0);
    CHECK(controls.height_db == -6.0);
    CHECK(controls.listener_balance == -0.5);
    CHECK(controls.overhead_balance == 0.25);
    CHECK(controls.trim_bypass[1] == 1);
    CHECK(controls.trim_bypass[2] == 0);

    trim.configs[1].balance_listener = 1.5;
    CHECK(!equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    trim.configs[1].balance_listener = -0.5;
    trim.configs[1].centre = std::numeric_limits<double>::quiet_NaN();
    CHECK(!equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    trim.configs[1].centre = 1.5;

    trim.warp_mode = 2;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    CHECK(controls.warp_mode == 2);
    trim.warp_mode = 3;
    CHECK(equal_power::parameters_from_oamd(&trim, layout714, &controls).ok());
    CHECK(controls.warp_mode == 3);
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_DISABLED);
    trim.warp_mode = 4;
    CHECK(equal_power::parameters_from_oamd(&trim, layout51, &controls).code() ==
          DEKOPHONY_ERR_INVALID_ARGUMENT);
    trim.warp_mode = 0;
    trim.global_trim_mode = 3;
    CHECK(!equal_power::parameters_from_oamd(&trim, layout51, &controls).ok());
    // A layout without trim semantics settles on disabled before the reserved
    // global mode is looked at.
    CHECK(equal_power::parameters_from_oamd(&trim, layout714, &controls).ok());
    CHECK(controls.trim_mode == EJOC_SPEAKER_TRIM_DISABLED);
}

void test_speaker_warp_and_trim() {
    equal_power::LayoutInfo layout51{};
    equal_power::LayoutInfo layout514{};
    CHECK(equal_power::layout_by_name("5.1", &layout51));
    CHECK(equal_power::layout_by_name("5.1.4", &layout514));

    ejoc_speaker_controls automatic51{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout51, &automatic51).ok());
    ejoc_speaker_controls automatic514{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout514, &automatic514).ok());

    // Warp 0 leaves the floor Y alone; warp 1 doubles it before the clamp.
    const std::vector<double> warp0 = {0.9126902722074105, 0, 0, 0, 0.18155106823708969, 0};
    const std::vector<double> warp1 = {0.85973219419392444, 0, 0, 0, 0.35612480624995158, 0};
    const std::vector<double> clamped = {0, 0, 0, 0, 0.70794578438413791, 0};
    check_gains(speaker_gains(layout51, automatic51, 0, 4096, 0), warp0);
    ejoc_speaker_controls warped = automatic51;
    warped.warp_mode = 1;
    check_gains(speaker_gains(layout51, warped, 0, 4096, 0), warp1);
    check_gains(speaker_gains(layout51, warped, 0, 24576, 0), clamped);

    // The height layer is not warped.
    const std::vector<double> height_top = {0, 0, 0, 0, 0, 0, 0.84139514164519513, 0, 0, 0};
    const std::vector<double> height_warp0 =
        speaker_gains(layout514, automatic514, 0, 4096, 32767);
    ejoc_speaker_controls warped514 = automatic514;
    warped514.warp_mode = 1;
    check_gains(height_warp0, height_top);
    check_gains(speaker_gains(layout514, warped514, 0, 4096, 32767), height_top);

    // Explicit trim with balance: warp then balance for the floor, balance on
    // the original Y for the trim evaluation.
    ejoc_speaker_controls explicit_controls = speaker_controls(
        1, EJOC_SPEAKER_TRIM_EXPLICIT);
    explicit_controls.surround_db = -6.0;
    explicit_controls.listener_balance = 9.0 / 16.0;
    explicit_controls.overhead_balance = -9.0 / 16.0;
    const std::vector<double> trimmed = {0.68117911059016056, 0, 0, 0, 0.41744281702545366, 0};
    check_gains(speaker_gains(layout51, explicit_controls, 0, 4096, 0), trimmed);
    // Per-object bypass keeps warp but drops balance and trim.
    const std::vector<double> bypassed = {0.92387494614065435, 0, 0, 0, 0.38269450465561039, 0};
    check_gains(speaker_gains(layout51, explicit_controls, 0, 4096, 0, true), bypassed);

    // Centre trim is local to the front-centre region; height trim scales with Z.
    ejoc_speaker_controls centre_controls = speaker_controls(0, EJOC_SPEAKER_TRIM_EXPLICIT);
    centre_controls.centre_db = -6.0;
    const std::vector<double> centre = {3.0688867071757785e-17, 0, 0.50118723362727224, 0, 0, 0};
    check_gains(speaker_gains(layout51, centre_controls, 16384, 0, 0), centre);
    ejoc_speaker_controls height_controls = speaker_controls(0, EJOC_SPEAKER_TRIM_EXPLICIT);
    height_controls.height_db = -6.0;
    const std::vector<double> height_half = {0.50059326485045341, 0, 0, 0, 0,
                                             0, 0.50059326485045341, 0, 0, 0};
    check_gains(speaker_gains(layout514, height_controls, 0, 0, 16384), height_half);

    // LFE passes straight through, untouched by warp, trim or balance.
    ejoc_speaker_renderer_handle handle =
        ejoc_speaker_renderer_create(layout51.speaker_bitfield);
    CHECK(handle != nullptr);
    if (handle != nullptr) {
        std::vector<float> input(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                     DEKOPHONY_OUTPUT_CHANNELS,
                                 0.0f);
        for (std::uint32_t sample = 0; sample < EJOC_SPEAKER_BLOCK_SAMPLES; ++sample) {
            input[sample * DEKOPHONY_OUTPUT_CHANNELS] = 0.25f;
        }
        std::vector<double> output(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                       layout51.channel_count,
                                   0.0);
        CHECK(ejoc_speaker_renderer_process(handle, input.data(), EJOC_SPEAKER_BLOCK_SAMPLES,
                                            0, nullptr, nullptr, nullptr, nullptr, nullptr,
                                            nullptr, &explicit_controls, output.data()) == 0);
        for (std::uint32_t sample = 0; sample < EJOC_SPEAKER_BLOCK_SAMPLES; ++sample) {
            for (std::uint32_t channel = 0; channel < layout51.channel_count; ++channel) {
                const double value = output[sample * layout51.channel_count + channel];
                CHECK(channel == 3 ? std::fabs(value - 0.25) <= 1e-15 : value == 0.0);
            }
        }
        // Warp modes above the two-bit OAMD field are rejected.
        ejoc_speaker_controls reserved = speaker_controls(4, EJOC_SPEAKER_TRIM_DISABLED);
        CHECK(ejoc_speaker_renderer_process(handle, input.data(), EJOC_SPEAKER_BLOCK_SAMPLES,
                                            0, nullptr, nullptr, nullptr, nullptr, nullptr,
                                            nullptr, &reserved, output.data()) != 0);
        ejoc_speaker_renderer_destroy(handle);
    }
}

// Warp 2/3 render the 5.1-family and 4.0 layouts through an expanded surround
// layout and fold the rear pair back; calibration stays on the target layout.
void test_speaker_surround_fold() {
    equal_power::LayoutInfo layout20{};
    equal_power::LayoutInfo layout40{};
    equal_power::LayoutInfo layout51{};
    equal_power::LayoutInfo layout512{};
    equal_power::LayoutInfo layout514{};
    equal_power::LayoutInfo layout71{};
    CHECK(equal_power::layout_by_name("2.0", &layout20));
    CHECK(equal_power::layout_by_name("4.0", &layout40));
    CHECK(equal_power::layout_by_name("5.1", &layout51));
    CHECK(equal_power::layout_by_name("5.1.2", &layout512));
    CHECK(equal_power::layout_by_name("5.1.4", &layout514));
    CHECK(equal_power::layout_by_name("7.1", &layout71));

    ejoc_speaker_controls pl2x{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout51, &pl2x).ok());
    pl2x.warp_mode = 2;
    ejoc_speaker_controls loro = pl2x;
    loro.warp_mode = 3;

    // PLIIx spreads the rear object into both surrounds; Lo/Ro keeps it on the
    // same side.  Nothing is normalized after the fold.
    const std::vector<double> pl2x_mid = {0, 0, 0, 0, 0.88868654605257746,
                                          0.13546740014942704};
    const std::vector<double> loro_mid = {0, 0, 0, 0, 0.92498492652336017, 0};
    const std::vector<double> pl2x_back = {0, 0, 0, 0, 0.93411653293116492,
                                           0.25030863131451864};
    const std::vector<double> loro_back = {0, 0, 0, 0, 1.0011865285504298, 0};
    check_gains(speaker_gains(layout51, pl2x, 0, 20480, 0), pl2x_mid);
    check_gains(speaker_gains(layout51, loro, 0, 20480, 0), loro_mid);
    check_gains(speaker_gains(layout51, pl2x, 0, 24576, 0), pl2x_back);
    check_gains(speaker_gains(layout51, loro, 0, 24576, 0), loro_back);

    // 4.0 adds a rear pair without adding centre or LFE.
    const std::vector<double> pl2x_40 = {0, 0, 0.93411653293116492, 0.25030863131451864};
    const std::vector<double> loro_40 = {0, 0, 1.0011865285504298, 0};
    const std::vector<double> loro_40_front = {0.85973646214220434, 0,
                                               0.35611450268596406, 0};
    check_gains(speaker_gains(layout40, pl2x, 0, 24576, 0), pl2x_40);
    check_gains(speaker_gains(layout40, loro, 0, 24576, 0), loro_40);
    check_gains(speaker_gains(layout40, loro, 0, 4096, 0), loro_40_front);

    // The height layer and the 5.1.4/5.1.2 geometry come from the 7.1 family.
    const std::vector<double> pl2x_512 = {0, 0, 0, 0, 0.64546952862797569,
                                          0.25210606107018951, 0.54573901433240524, 0};
    const std::vector<double> loro_512 = {0, 0, 0, 0, 0.7130211440987243, 0,
                                          0.54573901433240524, 0};
    const std::vector<double> pl2x_514 = {0, 0, 0, 0, 0.70368087041735738,
                                          0.27484211821501858, 0, 0,
                                          0.59495621031473322, 0};
    check_gains(speaker_gains(layout512, pl2x, 0, 28672, 16384), pl2x_512);
    check_gains(speaker_gains(layout512, loro, 0, 28672, 16384), loro_512);
    check_gains(speaker_gains(layout514, pl2x, 0, 28672, 16384), pl2x_514);

    // Calibration is selected for the final target, not the intermediate
    // layout: an explicit surround trim on 5.1 applies before the fold.
    ejoc_speaker_controls trimmed = pl2x;
    trimmed.trim_mode = EJOC_SPEAKER_TRIM_EXPLICIT;
    trimmed.surround_db = -6.0;
    const std::vector<double> pl2x_trim = {0, 0, 0, 0, 0.66130386161214494,
                                           0.17720494033407685};
    check_gains(speaker_gains(layout51, trimmed, 0, 24576, 0), pl2x_trim);
    // Per-object bypass drops balance and trim but keeps the fold.
    const std::vector<double> pl2x_bypass = {0, 0, 0, 0, 1.319474673818108,
                                             0.35357033947489241};
    check_gains(speaker_gains(layout51, trimmed, 0, 24576, 0, true), pl2x_bypass);

    // Layouts with both surround pairs, or none, render directly.
    ejoc_speaker_controls direct71{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout71, &direct71).ok());
    ejoc_speaker_controls pl2x71 = direct71;
    pl2x71.warp_mode = 2;
    check_gains(speaker_gains(layout71, pl2x71, 0, 24576, 0),
                speaker_gains(layout71, direct71, 0, 24576, 0));
    ejoc_speaker_controls direct20{};
    CHECK(equal_power::parameters_from_oamd(nullptr, layout20, &direct20).ok());
    ejoc_speaker_controls pl2x20 = direct20;
    pl2x20.warp_mode = 2;
    check_gains(speaker_gains(layout20, pl2x20, 0, 24576, 0),
                speaker_gains(layout20, direct20, 0, 24576, 0));

    // LFE passes through the folded output untouched.
    ejoc_speaker_renderer_handle handle =
        ejoc_speaker_renderer_create(layout51.speaker_bitfield);
    CHECK(handle != nullptr);
    if (handle != nullptr) {
        std::vector<float> input(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                     DEKOPHONY_OUTPUT_CHANNELS,
                                 0.0f);
        for (std::uint32_t sample = 0; sample < EJOC_SPEAKER_BLOCK_SAMPLES; ++sample) {
            input[sample * DEKOPHONY_OUTPUT_CHANNELS] = 0.25f;
        }
        std::vector<double> output(static_cast<std::size_t>(EJOC_SPEAKER_BLOCK_SAMPLES) *
                                       layout51.channel_count,
                                   0.0);
        CHECK(ejoc_speaker_renderer_process(handle, input.data(), EJOC_SPEAKER_BLOCK_SAMPLES,
                                            0, nullptr, nullptr, nullptr, nullptr, nullptr,
                                            nullptr, &pl2x, output.data()) == 0);
        for (std::uint32_t sample = 0; sample < EJOC_SPEAKER_BLOCK_SAMPLES; ++sample) {
            for (std::uint32_t channel = 0; channel < layout51.channel_count; ++channel) {
                const double value = output[sample * layout51.channel_count + channel];
                CHECK(channel == 3 ? std::fabs(value - 0.25) <= 1e-15 : value == 0.0);
            }
        }
        ejoc_speaker_renderer_destroy(handle);
    }
}

// Each scene can update the programme trim. Other scenes keep the previous controls.
void test_speaker_frame_trim_events() {
    equal_power::Renderer renderer;
    dekophony::speaker::Options options;
    options.layout = "5.1";
    options.metadata_offset = 1473;
    CHECK(renderer.open(options).ok());

    dekophony::audio::ObjectAudioFrame frame;
    frame.object_count = 1;
    frame.pcm_planar.assign(2 * frame.frame_samples, 0.0f);
    std::fill_n(frame.pcm_planar.data() + frame.frame_samples, frame.frame_samples, 1.0f);
    auto& scene = frame.metadata.emplace();
    scene.object_count = scene.block_count = 1;
    scene.blocks.emplace_back();
    scene.objects.emplace_back().blocks.emplace_back().render.qx = 0;
    auto render = [&](int y, int warp, const std::vector<double>& expected) {
        scene.has_trim = warp >= 0;
        if (scene.has_trim) { scene.trim.warp_mode = static_cast<std::uint32_t>(warp); }
        scene.objects[0].blocks[0].render.qy = y;
        std::vector<double> output;
        CHECK(renderer.render(frame, output).ok());
        CHECK(output.size() == frame.frame_samples * 6u);
        if (output.size() >= 1473u * 6u) {
            check_gains({output.begin() + 1472u * 6u, output.begin() + 1473u * 6u}, expected);
        }
        frame.pts_samples += frame.frame_samples;
    };
    render(4096, 1, {0.85973219419392444, 0, 0, 0, 0.35612480624995158, 0});
    // No trim element: warp 1 and automatic trim stay in effect.
    render(2048, -1, {0.9461247896349676, 0, 0, 0, 0.18820181552760662, 0});
    render(2048, 0, {0.96001622724230795, 0, 0, 0, 0.094556249720175942, 0});
    render(24576, 2, {0, 0, 0, 0, 0.93411653293116492, 0.25030863131451864});
}

void test_dbmd_and_axml_trim() {
    dekophony::oamd::OamdTrim trim{};
    trim.warp_mode = 2;
    trim.global_trim_mode = 2;
    trim.object_count = 16;
    trim.configs[0].kind = dekophony::oamd::TrimConfigKind::kDefault;
    trim.configs[1].kind = dekophony::oamd::TrimConfigKind::kDisabled;
    trim.configs[2].kind = dekophony::oamd::TrimConfigKind::kExplicit;
    trim.configs[2].presence = 0x1F;
    trim.configs[2].centre = 6.0;
    trim.configs[2].surround = -15.0;
    trim.configs[2].height = -36.0;
    trim.configs[2].balance_overhead = 1.0;
    trim.configs[2].balance_listener = -0.5;
    for (int index = 3; index < dekophony::oamd::kTrimConfigs; ++index) {
        trim.configs[index].kind = dekophony::oamd::TrimConfigKind::kDefault;
    }

    std::string dbmd;
    CHECK(adm::build_dbmd(joc_master_layout(), atmos::BinauralMode::Mid, &dbmd, &trim).ok());
    std::string segment9;
    std::string segment10;
    std::size_t offset = 4;
    while (offset + 2 < dbmd.size() && static_cast<unsigned char>(dbmd[offset]) != 0) {
        const std::size_t size =
            static_cast<std::size_t>(static_cast<unsigned char>(dbmd[offset + 1])) |
            (static_cast<std::size_t>(static_cast<unsigned char>(dbmd[offset + 2])) << 8);
        const std::size_t start = offset + 3;
        unsigned sum = static_cast<unsigned>(size);
        for (std::size_t i = 0; i < size; ++i) {
            sum += static_cast<unsigned char>(dbmd[start + i]);
        }
        sum += static_cast<unsigned char>(dbmd[start + size]);
        CHECK((sum & 0xFFu) == 0u);
        const unsigned id = static_cast<unsigned char>(dbmd[offset]);
        if (id == 9u) {
            segment9 = dbmd.substr(start, size);
        } else if (id == 10u) {
            segment10 = dbmd.substr(start, size);
        }
        offset = start + size + 1;
    }
    CHECK(segment9.size() == 248);
    CHECK(static_cast<unsigned char>(segment9[152]) == 2);
    CHECK(segment10.size() == 292);
    const std::string expected_configs = bytes_to_string(from_hex(
        "010000000000000000000000000000"
        "000000000000000000000000000000"
        "000000c040000070c1000010c27fc0"
        "010000000000000000000000000000"
        "010000000000000000000000000000"
        "010000000000000000000000000000"
        "010000000000000000000000000000"
        "010000000000000000000000000000"
        "010000000000000000000000000000"));
    CHECK(segment10.substr(7, 135) == expected_configs);
    // Trim configuration does not alter the bypass table or headphone modes.
    constexpr std::size_t bypass = 7 + 9 * 15;
    for (std::size_t i = 0; i < 25; ++i) {
        CHECK(static_cast<unsigned char>(segment10[bypass + i]) == 0);
        CHECK(static_cast<unsigned char>(segment10[bypass + 25 + i]) == (i == 3 ? 0u : 3u));
    }

    // Without a trim element the warp field keeps the template's zero.
    std::string plain;
    CHECK(adm::build_dbmd(joc_master_layout(), atmos::BinauralMode::Mid, &plain).ok());
    CHECK(plain.size() > 4);
    std::string plain_segment9;
    offset = 4;
    while (offset + 2 < plain.size() && static_cast<unsigned char>(plain[offset]) != 0) {
        const std::size_t size =
            static_cast<std::size_t>(static_cast<unsigned char>(plain[offset + 1])) |
            (static_cast<std::size_t>(static_cast<unsigned char>(plain[offset + 2])) << 8);
        const std::size_t start = offset + 3;
        if (static_cast<unsigned char>(plain[offset]) == 9u) {
            plain_segment9 = plain.substr(start, size);
        }
        offset = start + size + 1;
    }
    CHECK(plain_segment9.size() == 248);
    CHECK(static_cast<unsigned char>(plain_segment9[152]) == 0u);

    std::vector<adm::Track> tracks(15);
    const std::string axml = adm::build_axml(tracks, 1.0, 48000, joc_master_layout(), &trim);
    const std::string expected_block =
        "<DolbyAtmosMasterFile><DolbyMasterContentInfo><render_warp_mode>2</render_warp_mode>"
        "</DolbyMasterContentInfo><DolbyTrimModeSetup>"
        "<records><type>0</type></records>"
        "<records><type>1</type><centerTrim>0.000000</centerTrim>"
        "<surroundTrim>0.000000</surroundTrim><heightTrim>0.000000</heightTrim>"
        "<balanceOverhead>0.000000</balanceOverhead>"
        "<balanceListener>0.000000</balanceListener></records>"
        "<records><type>2</type><centerTrim>6.000000</centerTrim>"
        "<surroundTrim>-15.000000</surroundTrim><heightTrim>-36.000000</heightTrim>"
        "<balanceOverhead>1.000000</balanceOverhead>"
        "<balanceListener>-0.500000</balanceListener></records>"
        "<records><type>3</type></records><records><type>4</type></records>"
        "<records><type>5</type></records><records><type>6</type></records>"
        "<records><type>7</type></records><records><type>8</type></records>"
        "</DolbyTrimModeSetup><DolbyWarpMode>2</DolbyWarpMode></DolbyAtmosMasterFile>";
    const std::size_t found = axml.find(expected_block);
    CHECK(found != std::string::npos);
    CHECK(found < axml.find("</audioFormatExtended>"));
    const std::string plain_axml = adm::build_axml(tracks, 1.0, 48000, joc_master_layout());
    CHECK(plain_axml.find("<DolbyAtmosMasterFile>") == std::string::npos);
}

void test_adm_object_metadata() {
    std::vector<adm::Track> tracks(15);
    adm::Keyframe block;
    block.duration_samples = 48000;
    block.meta.gain = 0.5;
    block.meta.size[0] = 0.516155;
    block.meta.size[1] = 0.516155;
    block.meta.size[2] = 0.516155;
    block.meta.divergence = 0.25;
    tracks[1].blocks.push_back(block);
    const std::string axml = adm::build_axml(tracks, 1.0, 48000, joc_master_layout());
    CHECK(axml.find("<width>0.516155</width><height>0.516155</height><depth>0.516155</depth>") !=
          std::string::npos);
    CHECK(axml.find("<gain gainUnit=\"linear\">0.500000</gain>") != std::string::npos);
    CHECK(axml.find("<objectDivergence positionRange=\"0.250000\"/>") != std::string::npos);

    // Default metadata writes no fields.
    tracks[1].blocks[0].meta = adm::ObjectMetadata{};
    const std::string plain = adm::build_axml(tracks, 1.0, 48000, joc_master_layout());
    CHECK(plain.find("<width>") == std::string::npos);
    CHECK(plain.find("<gain ") == std::string::npos);
    CHECK(plain.find("<objectDivergence ") == std::string::npos);

    // TrajectoryBuilder carries block-0 metadata and drops divergence when the
    // next payload does not send it, matching the speaker renderer.
    adm::TrajectoryBuilder builder;
    dekophony::audio::ObjectAudioFrame frame;
    frame.object_count = 2;
    auto& scene = frame.metadata.emplace();
    scene.object_count = 3;
    scene.block_count = 1;
    scene.blocks.resize(1);
    scene.objects.resize(3);
    scene.objects[0].kind = dekophony::audio::ObjectKind::kBed;
    scene.program.bed_labels = {dekophony::audio::BedChannel::kLfe};
    auto& element = scene.objects[2];
    element.kind = dekophony::oamd::ObjectKind::kDynamic;
    element.blocks.resize(1);
    auto& render = element.blocks[0].render;
    render.gain_q = 2048;
    render.size_mode = 1;
    render.size_q[0] = render.size_q[1] = render.size_q[2] = 16384;
    render.divergence_q = 16384;
    builder.submit_frame(frame);
    frame.pts_samples = 40 * 1536;
    render.divergence_q = 0;
    builder.submit_frame(frame);
    std::vector<adm::Track> trajectory;
    CHECK(builder.build(96000, atmos::TrajectoryMode::Compact, &trajectory).ok());
    CHECK(trajectory[1].blocks.size() >= 2);
    CHECK(std::fabs(trajectory[1].blocks.front().meta.gain - 0.5) < 1e-12);
    CHECK(trajectory[1].blocks.back().meta.divergence == 0.0);
}

void test_pcm_resampler() {
    std::vector<float> dc(200, 0.5f);
    std::vector<float> up;
    CHECK(dekophony::io::resample_interleaved(dc.data(), 100, 2, 48000, 96000, &up).ok());
    CHECK(up.size() == 400);
    CHECK(std::fabs(up[100] - 0.5f) < 1.0e-3f);
    std::vector<float> down;
    CHECK(dekophony::io::resample_interleaved(up.data(), 200, 2, 96000, 48000, &down).ok());
    CHECK(down.size() == 200);
    CHECK(std::fabs(down[100] - 0.5f) < 1.0e-3f);

    for (const std::uint32_t rate :
         {44100u, 88200u, 176400u, 48000u, 96000u, 192000u}) {
        std::vector<float> input(200, 0.5f);
        std::vector<float> output;
        CHECK(dekophony::io::resample_interleaved(
                  input.data(), 100, 2, rate, 48000, &output)
                  .ok());
        const std::size_t expected = static_cast<std::size_t>(
            std::llround(100.0 * 48000.0 / static_cast<double>(rate)));
        CHECK(output.size() == expected * 2);
        CHECK(std::fabs(output[output.size() / 2] - 0.5f) < 1.0e-3f);
    }
}

void test_wav_input() {
    const std::string path = "dekophony_输入_テスト.wav";
    dekophony::io::WavWriter writer;
    const std::vector<float> samples{0.25f, -0.5f};
    CHECK(writer.open(path, 2, 48000, dekophony::io::SampleFormat::Float32, 1).ok());
    CHECK(writer.write(samples.data(), 1).ok());
    CHECK(writer.finalize().ok());
    dekophony::io::WavAudio wav;
    CHECK(dekophony::io::read_wav_file(path, &wav).ok());
    CHECK(wav.channels == 2 && wav.sample_rate == 48000 && wav.samples == samples);

    // A two-channel IEEE float WAV must not decode 16-bit words as doubles.
    std::FILE* file = dekophony::fs_utf8::fopen(path, "r+b");
    CHECK(file != nullptr);
    if (file) {
        std::fseek(file, 32, SEEK_SET);
        const unsigned char invalid_format[] = {4, 0, 16, 0};
        CHECK(std::fwrite(invalid_format, 1, sizeof(invalid_format), file) == sizeof(invalid_format));
        std::fclose(file);
        CHECK(dekophony::io::read_wav_file(path, &wav).code() == DEKOPHONY_ERR_INPUT_FORMAT);
    }
    CHECK(dekophony::fs_utf8::remove(path) == 0);
}

void test_wav_cli(const std::string& cli, const std::string& model) {
    const std::string input = "pcm 输入.WAV";
    const std::string output = "pcm output.wav";
    constexpr std::size_t frames = 8 * DEKOPHONY_FRAME_SAMPLES + 37;
    std::vector<float> pcm(frames * 6);
    pcm[0] = 0.25f;
    pcm[(frames - 1) * 6 + 3] = 0.5f;
    dekophony::io::WavWriter writer;
    CHECK(writer.open(input, 6, 48000, dekophony::io::SampleFormat::Float32, frames).ok());
    CHECK(writer.write(pcm.data(), frames).ok());
    CHECK(writer.finalize().ok());

    auto run = [&](std::initializer_list<std::string> args, unsigned expected = 0) {
        std::vector<std::string> command{cli, input};
        command.insert(command.end(), args);
        dekophony::test_io::ProcessResult result;
        const auto status = dekophony::test_io::run_process(command, &result);
        if (result.exit_code != expected) { std::printf("%s\n", result.output.c_str()); }
        CHECK(status.ok() == (expected == 0));
        CHECK(result.exit_code == expected);
    };
    run({"--speaker-layout", "7.1", "--dry-run", "-o", output});
    run({"--speaker-layout", "7.1", "--input-layout", "2.0", "-o", output}, 2);
    run({"--speaker-layout", "7.1", "--bed", input, "-o", output}, 2);
    run({"--speaker-layout", "7.1", "--output-rate", "0", "-o", output}, 2);
    run({"--speaker-layout", "7.1", "--speaker-metadata-offset", "1537", "--dry-run"}, 2);
    run({"--speaker-layout", "7.1", "-o", input}, 2);
    run({"--damf", "-o", output}, 2);
    CHECK(!dekophony::fs_utf8::exists(output));

    run({"--speaker-layout", "7.1", "-o", output});
    dekophony::io::WavAudio wav;
    CHECK(dekophony::io::read_wav_file(output, &wav).ok());
    CHECK(wav.channels == 8 && wav.sample_rate == 48000 && wav.samples.size() == frames * 8);
    if (wav.samples.size() == frames * 8) {
        CHECK(wav.samples[0] != 0.0f);  // The WAV scene starts without the JOC offset.
        CHECK(wav.samples[(frames - 1) * 8 + 3] == 0.5f);
    }
    CHECK(dekophony::fs_utf8::remove(output) == 0);

    if (!model.empty()) {
        run({"--input-layout", "5.1", "--binaural", "--personalized-headphone", model,
             "-o", output});
        CHECK(dekophony::io::read_wav_file(output, &wav).ok());
        CHECK(wav.channels == 2 && wav.sample_rate == 48000 && wav.samples.size() > 2 * frames);
        CHECK(dekophony::fs_utf8::remove(output) == 0);
        dekophony::test_io::ProcessResult result;
        CHECK(dekophony::test_io::run_process(
            {cli, "-", "--personalized-headphone", model, "-o", output}, &result, input).ok());
        dekophony::io::WavAudio piped;
        CHECK(dekophony::io::read_wav_file(output, &piped).ok() && piped.samples == wav.samples);
        CHECK(dekophony::fs_utf8::remove(output) == 0);
    }
    CHECK(dekophony::fs_utf8::remove(input) == 0);
}

void test_pipe_cli(const std::string& cli, const std::string& fixture) {
    namespace paths = dekophony::fs_utf8;
    const std::string input = "pipe input.bin", output = "pipe output.wav";
    auto run = [&](const std::string& source, std::initializer_list<std::string> args, unsigned expected = 0) {
        std::vector<std::string> command{cli, "-", "-o", output};
        command.insert(command.end(), args);
        dekophony::test_io::ProcessResult result;
        const auto status = dekophony::test_io::run_process(command, &result, source);
        if (result.exit_code != expected) { std::printf("%s\n", result.output.c_str()); }
        CHECK(status.ok() == (expected == 0) && result.exit_code == expected);
        return result.output;
    };
    CHECK(run(fixture, {"--metadata-only", "--print-metadata", "summary"}).find("frames=4") != std::string::npos);
    CHECK(run(fixture, {"--input-format", "eac3", "--duration", "0.01", "--metadata-only",
                        "--print-metadata", "summary"}).find("frames=1") != std::string::npos);
    CHECK(paths::remove(output + ".report.json") == 0);
    run(fixture, {"--audio-track", "1"}, 2);
    {
        auto src = paths::open_input(fixture);
        std::string data((std::istreambuf_iterator<char>(src)), {});
        CHECK(!data.empty());
        if (data.empty()) { return; }
        paths::open_output(input) << data.substr(0, data.size() - 1);
    }
    run(input, {"--metadata-only"}, 1);

    constexpr std::size_t frames = DEKOPHONY_FRAME_SAMPLES * 2 + 37;
    std::vector<float> pcm(frames * 6);
    pcm[0] = 0.25f;
    pcm[(frames - 1) * 6 + 3] = 0.5f;
    dekophony::io::WavWriter writer;
    CHECK(writer.open(input, 6, 48000, dekophony::io::SampleFormat::Float32, frames).ok());
    CHECK(writer.write(pcm.data(), frames).ok() && writer.finalize().ok());
    run(input, {"--input-format", "wav", "--speaker-layout", "7.1"});
    dekophony::io::WavAudio reference, actual;
    CHECK(dekophony::io::read_wav_file(output, &reference).ok());
    CHECK(reference.samples.size() == frames * 8 && reference.samples[(frames - 1) * 8 + 3] == 0.5f);
    // Emulate a non-seekable WAVEFORMATEXTENSIBLE producer, including an odd chunk.
    auto src = paths::open_input(input);
    std::string data((std::istreambuf_iterator<char>(src)), {});
    src.close();
    const auto tag = data.find("data");
    CHECK(tag != std::string::npos);
    if (tag == std::string::npos) { return; }
    data.replace(4, 4, 4, '\xff');
    data.replace(tag + 4, 4, 4, '\xff');
    data.insert(tag, "JUNK\x01\0\0\0x\0", 10);
    paths::open_output(input) << data;
    run(input, {"--speaker-layout", "7.1"});
    CHECK(dekophony::io::read_wav_file(output, &actual).ok() && actual.samples == reference.samples);
    run(input, {"--speaker-layout", "7.1", "--speaker-format", "int24",
                "--duration", "0.01", "--clip-action", "abort"});
    CHECK(dekophony::io::read_wav_file(output, &actual).ok());
    CHECK(actual.samples.size() == DEKOPHONY_FRAME_SAMPLES * 8);
    run(input, {"--speaker-layout", "7.1", "--speaker-format", "int24",
                "--gain-db", "12", "--clip-action", "float32"});
    CHECK(dekophony::io::read_wav_file(output, &actual).ok());
    CHECK(actual.samples.size() == frames * 8 && actual.samples[(frames - 1) * 8 + 3] > 1.0f);
    paths::open_output(input) << data.substr(data.find("data") + 8);
    run(input, {"--input-format", "f32le", "--speaker-layout", "7.1"}, 2);
    run(input, {"--input-format", "f32le", "--input-layout", "5.1", "--speaker-layout", "7.1"});
    CHECK(dekophony::io::read_wav_file(output, &actual).ok() && actual.samples == reference.samples);
    paths::open_output(input) << data.substr(0, data.size() - 1);
    run(input, {"--speaker-layout", "7.1"}, 1);
    paths::open_output(input) << data.substr(0, data.size() - 4);
    run(input, {"--speaker-layout", "7.1"}, 1);
    // A failed stream must leave a previously completed WAV intact.
    CHECK(dekophony::io::read_wav_file(output, &actual).ok() && actual.samples == reference.samples);
    CHECK(paths::remove(output) == 0);
    CHECK(paths::remove(input) == 0);
}

void test_int24_packing() {
    // Interleaved (L,R) for two frames: 0.0, +1.0, -1.0, +2.0 (clips).
    const float values[4] = {0.0f, 1.0f, -1.0f, 2.0f};
    std::string packed;
    dekophony::io::pack_int24(values, 2, 2, &packed);
    CHECK(packed.size() == 12);
    auto byte = [&](std::size_t index) {
        return static_cast<std::uint8_t>(packed[index]);
    };
    CHECK(byte(0) == 0x00 && byte(1) == 0x00 && byte(2) == 0x00);          // 0.0
    CHECK(byte(3) == 0xFF && byte(4) == 0xFF && byte(5) == 0x7F);          // +1.0
    CHECK(byte(6) == 0x01 && byte(7) == 0x00 && byte(8) == 0x80);          // -1.0
    CHECK(byte(9) == 0xFF && byte(10) == 0xFF && byte(11) == 0x7F);        // +2.0 clips
}

void test_utf8_paths() {
    // Non-ASCII paths must survive the OS boundary without code page conversion.
    const std::string directory = dekophony::fs_utf8::temp_directory();
    CHECK(!directory.empty());
    const std::string path = dekophony::fs_utf8::from_path(
        dekophony::fs_utf8::to_path(directory) / dekophony::fs_utf8::to_path("joc_テスト_須田景凪_测试.bin"));
    CHECK(dekophony::fs_utf8::from_path(dekophony::fs_utf8::to_path(path)) == path);

    std::FILE* file = dekophony::fs_utf8::fopen(path, "wb");
    CHECK(file != nullptr);
    if (file != nullptr) {
        const char payload[] = "dekophony-utf8";
        CHECK(std::fwrite(payload, 1, sizeof(payload) - 1u, file) == sizeof(payload) - 1u);
        std::fclose(file);
    }
    CHECK(dekophony::fs_utf8::exists(path));
    std::error_code error;
    CHECK(dekophony::fs_utf8::file_size(path, error) == sizeof("dekophony-utf8") - 1u);

    std::ifstream input = dekophony::fs_utf8::open_input(path);
    CHECK(input.good());
    std::string content(sizeof("dekophony-utf8") - 1u, '\0');
    input.read(content.data(), static_cast<std::streamsize>(content.size()));
    CHECK(content == "dekophony-utf8");
    input.close();

    std::ofstream output = dekophony::fs_utf8::open_output(path + ".copy");
    CHECK(output.good());
    output << content;
    output.close();
    CHECK(dekophony::fs_utf8::exists(path + ".copy"));

    CHECK(dekophony::fs_utf8::remove(path) == 0);
    CHECK(dekophony::fs_utf8::remove(path + ".copy") == 0);
    CHECK(!dekophony::fs_utf8::exists(path));
}

void test_process_runner() {
    // The CLI test helper must surface both the exit code and the child's stderr.
#if defined(_WIN32)
    const std::vector<std::string> command = {"cmd.exe", "/c", "echo boom 1>&2 & exit 3"};
#else
    const std::vector<std::string> command = {"/bin/sh", "-c", "echo boom 1>&2; exit 3"};
#endif
    dekophony::test_io::ProcessResult result;
    const dekophony::Status status = dekophony::test_io::run_process(command, &result);
    CHECK(!status.ok());
    CHECK(result.exit_code == 3u);
    CHECK(result.output.find("boom") != std::string::npos);
}

void test_npy_and_zip_writers() {
    using dekophony::io::NpyMember;
    // Python's repr, which is what json.dumps writes into the cache metadata.
    CHECK(dekophony::io::python_float_repr(48000.0) == "48000.0");
    CHECK(dekophony::io::python_float_repr(1.0) == "1.0");
    CHECK(dekophony::io::python_float_repr(0.001) == "0.001");
    CHECK(dekophony::io::python_float_repr(1.0e-5) == "1e-05");
    CHECK(dekophony::io::python_float_repr(1.5) == "1.5");
    CHECK(dekophony::io::python_float_repr(-2.25) == "-2.25");
    CHECK(dekophony::io::python_float_repr(1.0e16) == "1e+16");
    CHECK(dekophony::io::python_float_repr(1234567890123456.0) == "1234567890123456.0");

    // An NPY image must round-trip through the reader that loads the cache.
    const std::vector<double> values = {1.5, -2.25, 3.75, 4.0, 0.5, 0.25};
    std::vector<std::uint8_t> payload(values.size() * sizeof(double));
    std::memcpy(payload.data(), values.data(), payload.size());
    const std::vector<std::uint8_t> image = dekophony::io::npy_image("<f8", {2u, 3u}, payload);
    dekophony::io::NpyArray array;
    std::string error;
    CHECK(dekophony::io::parse_npy(image.data(), image.size(), &array, &error));
    CHECK(array.descr == "<f8");
    CHECK(dekophony::io::npy_shape_is(array, {2, 3}));
    std::vector<double> restored;
    CHECK(dekophony::io::npy_to_double(array, &restored, &error));
    CHECK(restored.size() == values.size());
    bool same = restored.size() == values.size();
    for (std::size_t index = 0; index < restored.size() && same; ++index) {
        same = restored[index] == values[index];
    }
    CHECK(same);

    // A Unicode scalar string member, as the cache stores its metadata.
    const std::string text = "{\"k\":\"v\"}";
    const std::vector<std::uint8_t> unicode = dekophony::io::utf8_to_utf32le(text);
    CHECK(unicode.size() == text.size() * 4u);
    CHECK(unicode[0] == static_cast<std::uint8_t>('{') && unicode[1] == 0u &&
          unicode[3] == 0u);
    const std::vector<std::uint8_t> text_image =
        dekophony::io::npy_image("<U" + std::to_string(text.size()), {}, unicode);
    CHECK(dekophony::io::parse_npy(text_image.data(), text_image.size(), &array, &error));
    std::string decoded;
    CHECK(dekophony::io::npy_unicode_to_utf8(array, &decoded, &error));
    CHECK(decoded == text);

    // The ZIP container round-trips through the archive reader.
    const std::string path = dekophony::fs_utf8::temp_directory() + "/dekophony_writer_test.npz";
    std::vector<NpyMember> members;
    NpyMember member;
    member.name = "band_center_frequencies_hz";
    member.descr = "<f8";
    member.shape = {2u, 3u};
    member.data = payload;
    members.push_back(member);
    CHECK(dekophony::io::write_zip(path, members, &error));
    dekophony::io::ZipArchive archive;
    CHECK(archive.open(path, &error));
    CHECK(archive.entries().size() == 1u);
    std::vector<std::uint8_t> read_back;
    CHECK(archive.read_member("band_center_frequencies_hz.npy", &read_back, &error));
    CHECK(read_back.size() == image.size());
    CHECK(read_back.size() == image.size() &&
          std::memcmp(read_back.data(), image.data(), image.size()) == 0);
    CHECK(dekophony::fs_utf8::remove(path) == 0);
}

// ---------------------------------------------------------------------------
// Generic file readers and Rosella model parsing.
//
// Everything below builds its input in memory, so the suite reads no external
// files; the parts that need one are exercised through their error paths.
// ---------------------------------------------------------------------------

constexpr double kPi = 3.14159265358979323846;

// A SimpleFreeFieldHRIR set with `measurements` directions on one 1 m shell and
// `taps` decaying taps per ear.  The values are closed-form placeholders; what
// the canonicaliser and the spherical-harmonic fit actually read is the
// geometry and the shape.





void test_rosella_model_errors() {
    // A real model is proprietary user data and is not part of this repository.
    // What can be checked without one is that every malformed input is reported
    // instead of being half-loaded.
    dekophony::hrtf::RosellaModel model;
    const std::string missing = dekophony::fs_utf8::temp_directory() + "/dekophony_absent.headphone";
    CHECK(!dekophony::hrtf::load_personalized_headphone(missing, &model).ok());
    CHECK(!dekophony::hrtf::load_personalized_headphone(missing, nullptr).ok());

    const std::string raw = dekophony::fs_utf8::temp_directory() + "/dekophony_raw.headphone";
    {
        std::ofstream stream = dekophony::fs_utf8::open_output(raw);
        stream << "rp binary model, not JSON";
    }
    const dekophony::Status raw_status = dekophony::hrtf::load_personalized_headphone(raw, &model);
    CHECK(!raw_status.ok());
    CHECK(raw_status.message().find("JSON") != std::string::npos);
    CHECK(dekophony::fs_utf8::remove(raw) == 0);

    const std::string empty = dekophony::fs_utf8::temp_directory() + "/dekophony_empty.headphone";
    {
        std::ofstream stream = dekophony::fs_utf8::open_output(empty);
        stream << "{}";
    }
    CHECK(!dekophony::hrtf::load_personalized_headphone(empty, &model).ok());
    CHECK(dekophony::fs_utf8::remove(empty) == 0);

    const std::string no_coefficients = dekophony::fs_utf8::temp_directory() + "/dekophony_no_coeff.headphone";
    {
        std::ofstream stream = dekophony::fs_utf8::open_output(no_coefficients);
        stream << "{\"personalized_hrtf\":{\"virtualizer_parameters\":{}}}";
    }
    const dekophony::Status status =
        dekophony::hrtf::load_personalized_headphone(no_coefficients, &model);
    CHECK(!status.ok());
    CHECK(status.message().find("rosella_coefficients") != std::string::npos);
    CHECK(dekophony::fs_utf8::remove(no_coefficients) == 0);
}

void test_public_filterbank_tables() {
    // Check the embedded arrays against the C-order bytes of the Python v1
    // archive, at their original precision. The public reconstruction uses
    // a separate numerical check for the QMF operator.
    const dekophony::hrtf::PublicFilterbankTables& tables = dekophony::hrtf::public_filterbank_tables();
    CHECK(tables.qmf_analysis.size() == 640);
    CHECK(tables.hybrid_low.size() == 2496);
    CHECK(tables.hybrid_indices.size() == 616);
    CHECK(tables.hybrid_values.size() == 154);
    CHECK(tables.qmf_basis.size() == 32768);
    CHECK(tables.qmf_taps.size() == 2560);
    CHECK(tables.hybrid_count == 154);

    auto hash_floats = [](const std::vector<double>& values, bool narrow) {
        dekophony::crypto::Sha256 hash;
        if (narrow) {
            std::vector<float> raw(values.size());
            for (std::size_t i = 0; i < values.size(); ++i) {
                raw[i] = static_cast<float>(values[i]);
            }
            hash.update(raw.data(), raw.size() * sizeof(float));
        } else {
            hash.update(values.data(), values.size() * sizeof(double));
        }
        return hash.finish_hex();
    };
    CHECK(hash_floats(tables.qmf_analysis, true) ==
          "aeff6c7117d41664b9c4bf03bbf563f5319ec1b8c551f171adbb90cf19d9d306");
    CHECK(hash_floats(tables.hybrid_low, true) ==
          "d00d36133b81ba699a7630c4df1be203fa1b7e371e595eaaebbe8957db322627");
    CHECK(hash_floats(tables.hybrid_values, true) ==
          "99409fdd9d20d1d7c2be16bbc1e2159c8042487227c72160850745164c9cee7f");
    CHECK(hash_floats(tables.qmf_basis, false) ==
          "a0c4a55385f6d6c7c92d7615c83ad5fbda51046d9ef785cac0b9ac9a760dc527");
    CHECK(hash_floats(tables.qmf_taps, false) ==
          "cd7756d060d51fbf02f44c1ce53cb6225b221099505c94c3f58d3bee6f428150");
    dekophony::crypto::Sha256 indices;
    indices.update(tables.hybrid_indices.data(),
                   tables.hybrid_indices.size() * sizeof(std::int16_t));
    CHECK(indices.finish_hex() ==
          "f5beb3220e4530fcf28e7f4da7f07e821074265d118c911d61a590e00753a573");
}

// Drives one objects16 stream over `block` and returns what it renders.  With
// `frame_at_a_time` each push carries a single frame; otherwise the whole batch
// goes in at once.  `peak` reports the largest backlog a push left behind.
std::vector<float> drive_objects16_stream(const std::vector<float>& block, std::size_t frames,
                                          bool frame_at_a_time, std::size_t* peak) {
    constexpr std::size_t kFrameValues = DEKOPHONY_OUTPUT_CHANNELS * DEKOPHONY_FRAME_SAMPLES;
    dekophony::stream::Stream stream;
    dekophony::stream::Config config;
    config.input = DEKOPHONY_STREAM_IN_PCM_OBJECTS16;
    config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    config.layout = "5.1";
    const dekophony::Status created = stream.create(config);
    CHECK(created.ok());
    if (!created.ok()) {
        return {};
    }
    const std::size_t channels = stream.info().output_channels;
    CHECK(channels != 0u);
    std::vector<float> pulled(4096u * channels);
    std::vector<float> rendered;
    const auto drain = [&] {
        for (;;) {
            std::size_t produced = 0;
            const dekophony::Status status = stream.pull(pulled.data(), 4096u, &produced);
            CHECK(status.ok());
            if (!status.ok() || produced == 0u) {
                return;
            }
            rendered.insert(rendered.end(), pulled.begin(),
                            pulled.begin() + static_cast<std::ptrdiff_t>(produced * channels));
        }
    };

    std::size_t consumed = 0;
    while (consumed < frames) {
        const std::size_t count = frame_at_a_time ? 1u : frames - consumed;
        std::size_t taken = 0;
        const dekophony::Status pushed = stream.push_objects16(
            block.data() + consumed * kFrameValues, count * DEKOPHONY_FRAME_SAMPLES, &taken);
        CHECK(pushed.ok());
        if (!pushed.ok()) {
            return rendered;
        }
        // A push takes everything it is given; only the rendering is bounded.
        CHECK(taken == count * DEKOPHONY_FRAME_SAMPLES);
        *peak = std::max(*peak, stream.buffered_samples());
        consumed += taken / DEKOPHONY_FRAME_SAMPLES;
        drain();
    }
    CHECK(stream.flush().ok());
    drain();
    return rendered;
}

void test_rosella_filterbank_config() {
    const auto reported = [](std::uint32_t selector, const char* personalized,
                             const char* field = "rosella_filterbank") {
        dekophony_task_config config{};
        config.struct_size = sizeof(config);
        config.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
        config.input_path = "input.eac3";
        config.output_path = "output.wav";
        config.operation = DEKOPHONY_OP_BINAURAL;
        config.binaural_mode = DEKOPHONY_BINAURAL_MID;
        config.personalized_headphone_path = personalized;
        config.rosella_filterbank = selector;
        std::vector<dekophony_validation_issue> issues;
        std::uint32_t errors = 0;
        dekophony::task::validate(config, &issues, &errors, *dekophony::decoder::make_default_decoder());
        for (const dekophony_validation_issue& issue : issues) {
            if (std::string(issue.field) == field) {
                return true;
            }
        }
        return false;
    };
    CHECK(!reported(DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC, "model.personalized_headphone"));
    CHECK(!reported(DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED, "model.personalized_headphone"));
    CHECK(reported(3u, "model.personalized_headphone"));
    CHECK(reported(DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED, nullptr, "personalized_headphone_path"));
    CHECK(reported(DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC, nullptr, "personalized_headphone_path"));

    dekophony_stream_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_ABI_VERSION;
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.output = DEKOPHONY_STREAM_OUT_BINAURAL;
    dekophony_stream* stream = nullptr;
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_ERR_INVALID_CONFIG);
    CHECK(stream == nullptr);
}

// A push renders every frame it makes ready, so the stream bounds how far ahead of
// the caller it renders.  A batch pushed at once must therefore leave a bounded
// backlog, and it must render the same samples as pushing one frame at a time.
void test_stream_render_ahead() {
    constexpr std::size_t kFrames = 32;
    constexpr std::size_t kFrameValues = DEKOPHONY_OUTPUT_CHANNELS * DEKOPHONY_FRAME_SAMPLES;
    std::vector<float> block(kFrames * kFrameValues);
    for (std::size_t index = 0; index < block.size(); ++index) {
        block[index] = static_cast<float>(std::sin(static_cast<double>(index) * 0.0007) * 0.25);
    }

    std::size_t frame_peak = 0;
    const std::vector<float> reference =
        drive_objects16_stream(block, kFrames, true, &frame_peak);
    std::size_t batch_peak = 0;
    const std::vector<float> batched = drive_objects16_stream(block, kFrames, false, &batch_peak);

    CHECK(!reference.empty());
    CHECK(batched == reference);
    // The batch is larger than the bound, so it cannot all be rendered at once.
    CHECK(batch_peak < kFrames * DEKOPHONY_FRAME_SAMPLES / 2u);
}

}  // namespace

// The JOC clipgain is the analysis-side scalar's per-frame factor: it scales the
// frame that carries it, ramps over that frame's first 256 samples, starts from
// the frame's own value after a reset, and never reaches LFE.
struct ClipGainInputs {
    std::vector<float> bed;
    std::vector<float> lfe;
    std::vector<std::uint8_t> n_bands;
    std::vector<std::uint8_t> n_dpoints;
    std::vector<std::uint8_t> slope;
    std::vector<std::uint8_t> offsets;
    std::vector<double> dq;

    ClipGainInputs()
        : bed(EJOC_CORE_CHANNELS * EJOC_FRAME_SAMPLES, 0.0f),
          lfe(EJOC_FRAME_SAMPLES, 0.0f),
          n_bands(EJOC_MAX_OBJECTS, 0),
          n_dpoints(EJOC_MAX_OBJECTS, 0),
          slope(EJOC_MAX_OBJECTS, 0),
          offsets(EJOC_MAX_OBJECTS * EJOC_MAX_DPOINTS, 0),
          dq(static_cast<std::size_t>(EJOC_MAX_OBJECTS) * EJOC_MAX_DPOINTS *
                 EJOC_MAX_CORE_CHANNELS * EJOC_MAX_PARAMETER_BANDS,
             0.0) {
        const double two_pi = 6.283185307179586476925286766559;
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            const double t = static_cast<double>(sample) / 48000.0;
            bed[sample] = static_cast<float>(0.05 * std::sin(two_pi * 440.0 * t));
            lfe[sample] = static_cast<float>(0.02 * std::sin(two_pi * 55.0 * t));
        }
        // Object 0 passes the first core channel through one parameter band.
        n_bands[0] = 1;
        n_dpoints[0] = 1;
        dq[0] = 1.0;
    }
};

bool clipgain_process(ejoc_renderer_handle handle, const ClipGainInputs& in, double clipgain,
                      std::vector<float>* out) {
    out->assign(static_cast<std::size_t>(EJOC_OUTPUT_CHANNELS) * EJOC_FRAME_SAMPLES, 0.0f);
    return ejoc_renderer_process(handle, in.bed.data(), in.lfe.data(), EJOC_CORE_CHANNELS, 0u, 1u,
                                 in.n_bands.data(), in.n_dpoints.data(), in.slope.data(),
                                 in.offsets.data(), in.dq.data(), clipgain, 1.0f, 1.0f,
                                 out->data()) == 0;
}

// The status struct only grows by appending fields: both the current size and
// the size that ended at `ended` are accepted, and an unrelated size is rejected.
void test_pcm_layout_stream() {
    dekophony_stream_config config{};
    config.struct_size = sizeof(config);
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.output = DEKOPHONY_STREAM_OUT_PCM_OBJECTS16;
    dekophony_stream* stream = nullptr;
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_OK);
    if (!stream) { return; }
    std::vector<float> pcm(6 * 1024, 0.0f);
    dekophony_stream_buffer buffer{};
    buffer.struct_size = sizeof(buffer);
    buffer.kind = config.input;
    buffer.channels = 6;
    buffer.sample_rate = 48000;
    buffer.pcm = pcm.data();
    for (const auto count : {512u, 1024u, 37u}) {
        buffer.sample_count = count;
        pcm[0] = static_cast<float>(count);
        if (count == 37) { pcm[36 * 6 + 3] = 0.25f; }
        std::uint32_t consumed = 0;
        CHECK(dekophony_stream_push(stream, &buffer, &consumed, nullptr) == DEKOPHONY_OK);
        CHECK(consumed == count);
    }
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);
    dekophony_stream_status_info info{};
    info.struct_size = sizeof(info);
    CHECK(dekophony_stream_status(stream, &info) == DEKOPHONY_OK);
    CHECK(info.samples_in == 1573 && info.frames_in == 2);
    constexpr auto n = DEKOPHONY_FRAME_SAMPLES;
    std::vector<float> out(2 * 16 * n);
    buffer.kind = config.output;
    buffer.channels = 16;
    buffer.out_pcm = out.data();
    buffer.sample_count = 2 * n;
    std::uint32_t produced = 0;
    CHECK(dekophony_stream_pull(stream, &buffer, &produced) == DEKOPHONY_OK);
    CHECK(produced == 2 * n);
    CHECK(out[n] == 512 && out[n + 512] == 1024);
    CHECK(out[16 * n + 36] == 0.25f && out[16 * n + 37] == 0.0f);
    CHECK(out[17 * n] == 37 && out[17 * n + 37] == 0);
    CHECK(dekophony_stream_reset(stream) == DEKOPHONY_OK);
    CHECK(dekophony_stream_destroy(stream) == DEKOPHONY_OK);

    // The speaker offset can lie beyond the real samples of a single short frame.
    stream = nullptr;
    config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    config.speaker_layout_name = "5.1";
    config.speaker_metadata_offset = 64;
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_OK);
    if (!stream) { return; }
    buffer.kind = config.input;
    buffer.channels = 6;
    buffer.sample_count = 37;
    buffer.out_pcm = nullptr;
    buffer.pcm = pcm.data();
    CHECK(dekophony_stream_push(stream, &buffer, nullptr, nullptr) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);
    CHECK(dekophony_stream_status(stream, &info) == DEKOPHONY_OK);
    CHECK(info.samples_in == 37 && info.samples_out == n);
    buffer.kind = config.output;
    buffer.sample_count = n;
    buffer.out_pcm = out.data();
    CHECK(dekophony_stream_pull(stream, &buffer, &produced) == DEKOPHONY_OK);
    CHECK(produced == n && out[0] == 0 && out[36 * 6 + 3] == 0.25f);
    CHECK(dekophony_stream_destroy(stream) == DEKOPHONY_OK);
}

void test_stream_status_struct_sizes() {
    dekophony_stream_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = 1;
    config.input = DEKOPHONY_STREAM_IN_EAC3;
    config.output = DEKOPHONY_STREAM_OUT_SPEAKER;
    config.speaker_layout_name = "7.1";
    dekophony_stream* stream = nullptr;
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_OK);
    CHECK(stream != nullptr);
    if (stream == nullptr) {
        return;
    }
    dekophony_stream_status_info legacy{};
    legacy.struct_size =
        static_cast<std::uint32_t>(offsetof(dekophony_stream_status_info, truncated_joc_frames));
    legacy.struct_version = 1;
    CHECK(dekophony_stream_status(stream, &legacy) == DEKOPHONY_OK);
    CHECK(legacy.output_channels == 8u);
    CHECK(legacy.truncated_joc_frames == 0u);
    dekophony_stream_status_info current{};
    current.struct_size = sizeof(current);
    current.struct_version = 1;
    CHECK(dekophony_stream_status(stream, &current) == DEKOPHONY_OK);
    CHECK(current.output_channels == 8u);
    CHECK(current.truncated_joc_frames == 0u);
    dekophony_stream_status_info rejected{};
    rejected.struct_size = 64;
    rejected.struct_version = 1;
    CHECK(dekophony_stream_status(stream, &rejected) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    CHECK(dekophony_stream_destroy(stream) == DEKOPHONY_OK);
}

void test_clipgain_first_frame_uses_its_own_gain() {
    const ClipGainInputs in;
    std::vector<float> unity;
    std::vector<float> doubled;
    auto render = [&in](double clipgain, std::vector<float>* out) {
        ejoc_renderer_handle handle = ejoc_renderer_create();
        ejoc_renderer_set_threads(handle, 1);
        const bool ok = clipgain_process(handle, in, clipgain, out);
        ejoc_renderer_destroy(handle);
        return ok;
    };
    CHECK(render(1.0, &unity));
    CHECK(render(2.0, &doubled));

    float peak = 0.0f;
    bool scaled = true;
    for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
        const float value = unity[EJOC_FRAME_SAMPLES + sample];  // object 0 is channel 1
        peak = std::max(peak, std::fabs(value));
        if (doubled[EJOC_FRAME_SAMPLES + sample] != 2.0f * value) {
            scaled = false;
        }
    }
    // A fresh handle takes the current gain with no transition.
    CHECK(peak > 1.0e-3f);
    CHECK(scaled);
    // The LFE now carries the same full clipgain: a fresh ring starts with 1217
    // zero samples and the rest scales by the frame's gain (2x is exact).
    bool lfe_scaled = true;
    for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
        if (doubled[static_cast<std::size_t>(sample)] !=
            2.0f * unity[static_cast<std::size_t>(sample)]) {
            lfe_scaled = false;
            break;
        }
    }
    CHECK(lfe_scaled);
    for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
        CHECK(unity[static_cast<std::size_t>(sample)] == 0.0f);
    }
}

void test_clipgain_change_applies_to_the_current_frame() {
    const ClipGainInputs in;
    std::vector<float> changed;
    std::vector<float> held;
    auto run = [&in](double second_gain, std::vector<float>* out) {
        ejoc_renderer_handle handle = ejoc_renderer_create();
        ejoc_renderer_set_threads(handle, 1);
        std::vector<float> first;
        const bool ok = clipgain_process(handle, in, 1.0, &first) &&
                        clipgain_process(handle, in, second_gain, out);
        ejoc_renderer_destroy(handle);
        return ok;
    };
    CHECK(run(2.0, &changed));
    CHECK(run(1.0, &held));

    // The change has to land in the frame carrying it; a one-frame-late gain
    // would make these two frames identical.
    double difference = 0.0;
    double energy = 0.0;
    for (int object = 1; object < EJOC_OUTPUT_CHANNELS; ++object) {
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            const std::size_t index =
                static_cast<std::size_t>(object) * EJOC_FRAME_SAMPLES + sample;
            difference += std::fabs(static_cast<double>(changed[index]) - held[index]);
            energy += std::fabs(static_cast<double>(held[index]));
        }
    }
    CHECK(difference > 0.05 * energy);

    // The analysis delay lines and the QMF windows hold the new gain back by
    // about 1400 samples, so the start of the frame still carries the old value
    // and the end is scaled by the new one.
    bool head_intact = true;
    for (int sample = 0; sample < 256; ++sample) {
        const std::size_t index = static_cast<std::size_t>(EJOC_FRAME_SAMPLES) + sample;
        if (changed[index] != held[index]) {
            head_intact = false;
        }
    }
    CHECK(head_intact);

    double tail = 0.0;
    for (int sample = 1504; sample < EJOC_FRAME_SAMPLES; ++sample) {
        const std::size_t index = static_cast<std::size_t>(EJOC_FRAME_SAMPLES) + sample;
        tail = std::max(tail, std::fabs(static_cast<double>(changed[index]) -
                                       2.0 * static_cast<double>(held[index])));
    }
    CHECK(tail < 1.0e-4);
}

void test_clipgain_reset_clears_the_previous_gain() {
    const ClipGainInputs in;
    std::vector<float> scratch;
    std::vector<float> after_reset;
    std::vector<float> fresh;

    ejoc_renderer_handle handle = ejoc_renderer_create();
    ejoc_renderer_set_threads(handle, 1);
    CHECK(clipgain_process(handle, in, 3.0, &scratch));
    CHECK(clipgain_process(handle, in, 3.0, &scratch));
    CHECK(ejoc_renderer_reset(handle) == 0);
    CHECK(clipgain_process(handle, in, 1.0, &after_reset));
    ejoc_renderer_destroy(handle);

    ejoc_renderer_handle pristine = ejoc_renderer_create();
    ejoc_renderer_set_threads(pristine, 1);
    CHECK(clipgain_process(pristine, in, 1.0, &fresh));
    ejoc_renderer_destroy(pristine);

    // No gain state may survive the reset: the first frame must match a fresh
    // renderer instead of ramping down from the previous 3x.
    CHECK(after_reset.size() == fresh.size());
    CHECK(std::memcmp(after_reset.data(), fresh.data(),
                      sizeof(float) * after_reset.size()) == 0);
}

// ---------------------------------------------------------------------------
// JOC frame-level core: clipgain formula, frame status, offset_ts validation,
// LFE clipgain ramp, 8-plane passthrough, seq state machine and the
// no-previous-state interpolation rules.
// ---------------------------------------------------------------------------

struct JocBitWriter {
    std::vector<std::uint8_t> bytes;
    std::size_t bit_count = 0;

    void write(std::uint32_t value, int count) {
        for (int index = count - 1; index >= 0; --index) {
            if ((bit_count & 7u) == 0u) {
                bytes.push_back(0u);
            }
            if (((value >> index) & 1u) != 0u) {
                bytes.back() |= static_cast<std::uint8_t>(1u << (7u - (bit_count & 7u)));
            }
            ++bit_count;
        }
    }
};

bool huffman_path(const int (*nodes)[2], int count, int value, std::vector<int>* path) {
    struct Entry {
        int node;
        std::vector<int> path;
    };
    std::vector<Entry> queue;
    queue.push_back({0, {}});
    for (std::size_t index = 0; index < queue.size() && index < 4096u; ++index) {
        const int node = queue[index].node;
        if (node < 0) {
            if (-node - 1 == value) {
                *path = queue[index].path;
                return true;
            }
            continue;
        }
        if (node >= count) {
            continue;
        }
        std::vector<int> left = queue[index].path;
        left.push_back(0);
        queue.push_back({nodes[node][0], std::move(left)});
        std::vector<int> right = queue[index].path;
        right.push_back(1);
        queue.push_back({nodes[node][1], std::move(right)});
    }
    return false;
}

void write_huffman_symbol(JocBitWriter* writer, const int (*nodes)[2], int count, int value) {
    std::vector<int> path;
    CHECK(huffman_path(nodes, count, value, &path));
    for (const int bit : path) {
        writer->write(static_cast<std::uint32_t>(bit), 1);
    }
}

// One synthetic ID14 payload with at most one present object (object 0), one
// parameter band, dense syntax and 5 core channels.
struct Id14Spec {
    std::uint8_t dmx_config_idx = 3;
    std::uint32_t num_objects_bits = 0;  // declares one object
    std::uint8_t ext_config_idx = 0;
    std::uint8_t clipgain_x = 4;
    std::uint8_t clipgain_y = 0;
    std::uint32_t seq = 1;
    bool present = false;
    std::uint8_t n_bands_idx = 0;  // one parameter band
    std::uint8_t sparse = 0;
    std::uint8_t quant = 0;
    std::uint8_t slope = 0;
    bool two_data_points = false;
    std::uint8_t offset0 = 0;
    std::uint8_t offset1 = 0;
    bool trailing = false;
};

std::vector<std::uint8_t> make_id14_payload(const Id14Spec& spec) {
    JocBitWriter writer;
    writer.write(spec.dmx_config_idx, 3);
    writer.write(spec.num_objects_bits, 6);
    writer.write(spec.ext_config_idx, 3);
    writer.write(spec.clipgain_x, 3);
    writer.write(spec.clipgain_y, 5);
    writer.write(spec.seq, 10);
    const std::uint32_t declared = spec.num_objects_bits + 1u;
    const std::uint32_t objects = declared > 15u ? 15u : declared;
    for (std::uint32_t object = 0; object < objects; ++object) {
        const bool present = object == 0u && spec.present;
        writer.write(present ? 1u : 0u, 1);
        if (!present) {
            continue;
        }
        writer.write(spec.n_bands_idx, 3);
        writer.write(spec.sparse, 1);
        writer.write(spec.quant, 1);
        writer.write(spec.slope, 1);
        writer.write(spec.two_data_points ? 1u : 0u, 1);
        if (spec.slope == 1u) {
            writer.write(spec.offset0, 5);
            if (spec.two_data_points) {
                writer.write(spec.offset1, 5);
            }
        }
    }
    if (spec.present && spec.sparse == 0u) {
        constexpr int kCount = static_cast<int>(sizeof(joc_huff_code_coarse_generic) /
                                                sizeof(joc_huff_code_coarse_generic[0]));
        const int points = spec.two_data_points ? 2 : 1;
        for (int point = 0; point < points; ++point) {
            for (int channel = 0; channel < 5; ++channel) {
                write_huffman_symbol(&writer, joc_huff_code_coarse_generic, kCount, 0);
            }
        }
    }
    while ((writer.bit_count & 7u) != 0u) {
        writer.write(0u, 1);
    }
    if (spec.trailing) {
        writer.bytes.push_back(0u);
        writer.bytes.push_back(0u);
    }
    return writer.bytes;
}

void test_joc_clipgain_formula() {
    struct Case {
        std::uint8_t x;
        std::uint8_t y;
        double expected;
    };
    const Case cases[] = {
        {0, 0, 0.0625}, {2, 8, 0.3125}, {3, 0, 0.5}, {4, 0, 1.0},
        {4, 16, 1.5},   {5, 16, 3.0},   {7, 31, 15.75},
    };
    for (const Case& item : cases) {
        Id14Spec spec;
        spec.clipgain_x = item.x;
        spec.clipgain_y = item.y;
        spec.seq = 7;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK);
        CHECK(params.clipgain == item.expected);
        CHECK(params.seq_count == 7u);
        CHECK(params.n_channels == 5u);
    }
}

void test_joc_parse_status_and_offset_ts() {
    // Unsupported downmix configuration: status 2, and the object syntax is not
    // expanded because the core channel count is unknown.
    {
        Id14Spec spec;
        spec.dmx_config_idx = 5;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_UNSUPPORTED_DMX);
        CHECK(params.n_channels == 0u);
        CHECK(params.n_objects == 0u);
    }
    // More than 15 declared objects: the count is clamped and the
    // corresponding frame status is reported, while the frame still parses.
    {
        Id14Spec spec;
        spec.num_objects_bits = 15;  // declares 16 objects
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_OBJECTS_CLAMPED);
        CHECK(params.objects_clamped == 1u);
        CHECK(params.n_objects == 15u);
        CHECK(params.n_channels == 5u);
    }
    // Legal raw 5-bit offset_ts values stay as coded (no +1).
    {
        Id14Spec spec;
        spec.present = true;
        spec.slope = 1;
        spec.two_data_points = true;
        spec.offset0 = 5;
        spec.offset1 = 10;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK);
        CHECK(params.objects[0].offset_ts[0] == 5u);
        CHECK(params.objects[0].offset_ts[1] == 10u);
        CHECK(params.objects[0].n_dpoints == 2u);
        CHECK((params.present_mask & 1u) != 0u);
    }
    // offset_ts outside 0..23 -> status 5.
    {
        Id14Spec spec;
        spec.present = true;
        spec.slope = 1;
        spec.two_data_points = true;
        spec.offset0 = 24;
        spec.offset1 = 25;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_BAD_OFFSET_TS);
        CHECK(params.objects[0].offset_ts[0] == 24u);
    }
    // Non-increasing offset_ts -> status 5.
    {
        Id14Spec spec;
        spec.present = true;
        spec.slope = 1;
        spec.two_data_points = true;
        spec.offset0 = 10;
        spec.offset1 = 10;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_BAD_OFFSET_TS);
    }
    // Data after the byte alignment of joc_data -> status 6.
    {
        Id14Spec spec;
        spec.present = true;
        spec.trailing = true;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_TRAILING_DATA);
        CHECK(params.trailing_bits > 0u);
    }
    // The same payload without the extra bytes is a normal frame.
    {
        Id14Spec spec;
        spec.present = true;
        const std::vector<std::uint8_t> payload = make_id14_payload(spec);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_id14(payload.data(), payload.size(), &params, nullptr).ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK);
        CHECK(params.objects[0].n_bands == 1u);
        CHECK(params.present_mask == 1u);
    }
}

// Helpers for the truncated-payload tests.  The container is byte aligned and
// carries one ID11 and one ID14 payload, the shape a JOC syncframe carries; the
// bytes are not a real E-AC-3 frame because the container scan only needs the
// EMDF syncword.
std::vector<std::uint8_t> make_joc_emdf_container(const std::vector<std::uint8_t>& oamd,
                                                  const std::vector<std::uint8_t>& joc) {
    JocBitWriter body;
    body.write(0, 2);  // emdf_version
    body.write(0, 3);  // key_id
    for (int index = 0; index < 2; ++index) {
        const bool first = index == 0;
        const std::vector<std::uint8_t>& payload = first ? oamd : joc;
        body.write(first ? 11u : 14u, 5);
        body.write(0, 1);  // has_sample_offset
        body.write(0, 1);  // has_duration
        body.write(1, 1);  // has_group_id
        body.write(0, 2);  // group_id, one variable_bits(2) group
        body.write(0, 1);  // end of the variable_bits chain
        body.write(0, 1);  // has_codec_data
        body.write(0, 1);  // discard_unknown_payload
        body.write(1, 1);  // payload_frame_aligned
        body.write(0, 2);  // alignment padding
        body.write(0, 7);  // alignment padding
        if (payload.size() >= 256) {
            body.write(static_cast<std::uint32_t>(payload.size() / 256 - 1), 8);
            body.write(1, 1);
        }
        body.write(static_cast<std::uint32_t>(payload.size() % 256), 8);
        body.write(0, 1);
        for (const std::uint8_t byte : payload) {
            body.write(byte, 8);
        }
    }
    body.write(0, 5);  // payload id 0 terminates the container
    std::vector<std::uint8_t> out;
    out.push_back(0x58);
    out.push_back(0x38);
    const std::size_t length = (body.bit_count + 7u) / 8u;
    out.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(length & 0xFFu));
    out.insert(out.end(), body.bytes.begin(), body.bytes.end());
    return out;
}

// A JOC payload that ends inside joc_data is a damaged frame, not a transport
// error: the header and object parameters stay available, so the frame keeps
// its classification and the renderer can hold the previous matrices.  A
// payload too short to hold the joc_header is not classifiable.
void test_joc_truncated_payload_status() {
    Id14Spec spec;
    spec.present = true;
    const std::vector<std::uint8_t> full = make_id14_payload(spec);
    dekophony_frame_params parsed{};
    CHECK(dekophony::joc::parse_id14(full.data(), full.size(), &parsed, nullptr).ok());
    CHECK(parsed.status == DEKOPHONY_FRAME_STATUS_OK);

    // Drop the last byte: object 0's five dense MTX symbols no longer fit.
    std::vector<std::uint8_t> cut(full.begin(), full.end() - 1);
    dekophony_frame_params params{};
    CHECK(dekophony::joc::parse_id14(cut.data(), cut.size(), &params, nullptr).ok());
    CHECK(params.status == DEKOPHONY_FRAME_STATUS_TRUNCATED);
    CHECK(params.dmx_config_idx == 3u);
    CHECK(params.n_channels == 5u);
    CHECK(params.n_objects == 1u);
    CHECK(params.objects[0].present == 1u);
    CHECK(params.objects[0].n_bands == 1u);
    CHECK(params.objects[0].n_dpoints == 1u);
    CHECK(params.present_mask == 1u);
    CHECK(params.data_end_bits == cut.size() * 8u);

    // One, two and three bytes cannot hold the full 30-bit fixed header
    // (joc_header + clipgain + seq_count), so the payload stays an
    // unclassifiable transport error.
    for (std::size_t short_len = 1u; short_len <= 3u; ++short_len) {
        std::vector<std::uint8_t> short_payload(full.begin(), full.begin() + short_len);
        dekophony_frame_params short_params{};
        CHECK(dekophony::joc::parse_id14(short_payload.data(), short_payload.size(), &short_params,
                                   nullptr)
                  .code() == DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
    }

    // The strict padding verifier keeps reporting the truncation.
    std::uint32_t trailing = 0;
    CHECK(dekophony::joc::check_id14_padding(cut.data(), cut.size(), &trailing).code() ==
          DEKOPHONY_ERR_BITSTREAM_TRUNCATED);
}

void test_joc_container_selection() {
    Id14Spec spec;
    spec.present = true;
    const std::vector<std::uint8_t> oamd(8, 0);
    const auto good = make_joc_emdf_container(oamd, make_id14_payload(spec));
    const auto bad = make_joc_emdf_container(oamd, {});
    dekophony::emdf::Container container;
    bool present = true;
    bool extra = true;
    const std::uint8_t core[] = {0, 0, 0, 0};
    CHECK(dekophony::joc::find_joc_emdf(core, sizeof(core), &container, &present, &extra).ok());
    CHECK(!present && !extra);
    CHECK(dekophony::joc::find_joc_emdf(core, sizeof(core), &container).code() == DEKOPHONY_ERR_EMDF_TRANSPORT);

    auto frame = bad;
    frame.insert(frame.end(), good.begin(), good.end());
    CHECK(dekophony::joc::find_joc_emdf(frame.data(), frame.size(), &container, &present, &extra).ok());
    CHECK(present && extra && container.start_bit == 8 * bad.size());
    frame.insert(frame.end(), good.begin(), good.end());
    CHECK(dekophony::joc::find_joc_emdf(frame.data(), frame.size(), &container, &present, &extra).code()
          == DEKOPHONY_ERR_EMDF_TRANSPORT);
}

// Six silent 5.1 blocks with independently sized, unaligned skip fields.
std::vector<std::uint8_t> skip_frame(const std::vector<std::uint8_t>& data,
                                     std::array<std::size_t, 6> lengths) {
    JocBitWriter w;
    w.write(0x0b77, 16);
    w.write(0, 16);    // independent 0, fill in frmsiz below
    w.write(0x3f, 8);  // 48 kHz, six blocks, 3/2 + LFE
    w.write(16, 5);
    w.write(31, 5);
    w.write(0, 4);
    w.write(0x22, 12); // explicit dither flags and skipflde
    w.write(0, 6);     // no coupling
    w.write(0, 25);    // D15 then reuse
    w.write(32, 6);    // LFE exponents
    w.write(0, 25);
    w.write(0, 11);    // zero bit allocation and no block start codes
    std::size_t pos = 0;
    for (int b = 0; b < 6; ++b) {
        w.write(0, 7);
        if (!b) {
            w.write(0, 30);
            for (int c = 0; c < 6; ++c) {
                w.write(15, 4);
                for (int k = 0; k < (c == 5 ? 2 : 24); ++k) { w.write(62, 7); }
                if (c != 5) { w.write(0, 2); }
            }
        }
        w.write(0, 1);
        const auto n = lengths[b];
        w.write(n != 0, 1);
        if (n) {
            w.write(static_cast<unsigned>(n), 9);
            for (std::size_t i = 0; i < n; ++i) { w.write(data.at(pos++), 8); }
        }
    }
    w.write(0, 2); // auxdatae and crcrsv
    while (w.bit_count % 16) { w.write(0, 1); }
    auto& bytes = w.bytes;
    const auto words = bytes.size() / 2; // final CRC word still to come
    bytes[2] = static_cast<std::uint8_t>(words >> 8);
    bytes[3] = static_cast<std::uint8_t>(words);
    unsigned crc = 0;
    for (std::size_t i = 2; i < bytes.size(); ++i) {
        crc ^= unsigned(bytes[i]) << 8;
        for (int j = 0; j < 8; ++j) { crc = ((crc << 1) & 65535) ^ ((crc & 32768) ? 0x8005 : 0); }
    }
    w.write(crc, 16);
    return bytes;
}

void test_fragmented_joc() {
    const auto id14 = make_id14_payload(Id14Spec{});
    const auto id11 = from_hex("0304680004545313880D45301000");
    const auto data = make_joc_emdf_container(id11, id14);
    const auto frame = skip_frame(data, {data.size() - 3, 0, 0, 3});
    const auto fields = dekophony::eac3::read_skip_fields(frame);
    CHECK(fields.size() == 2);
    if (fields.size() != 2) { return; }

    // Reading across the gap happens to yield a valid ID14 with the wrong
    // sequence number. Retrying only on parse failures would miss this case.
    dekophony::emdf::Container c;
    dekophony_frame_params params{};
    CHECK(dekophony::emdf::parse_at(frame.data(), frame.size(), fields[0].start_bit, &c).ok());
    CHECK(dekophony::joc::parse_joc_container(frame.data(), frame.size(), c, &params, nullptr).ok());
    CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK && params.seq_count == 0);
    CHECK(dekophony::joc::parse_eac3_frame(frame.data(), frame.size(), &params, &c, nullptr).ok());
    CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK && params.seq_count == 1);
    std::vector<std::uint8_t> copy;
    dekophony::emdf::extract_container_bytes(frame.data(), frame.size(), c, &copy);
    CHECK(copy == data);

    // Both payloads cross a gap. The public C descriptors retain physical
    // offsets and work with the original frame after the parser returns.
    const auto three = skip_frame(data, {12, 0, data.size() - 15, 3});
    dekophony_emdf_info info{};
    CHECK(dekophony_parse_eac3_frame(three.data(), three.size(), &params, &info) == DEKOPHONY_OK);
    CHECK(info.payload_count == 2 && info.container_bytes == data.size());
    for (unsigned i = 0; i < info.payload_count; ++i) {
        const auto& entry = info.payloads[i];
        const auto& expected = i == 0 ? id11 : id14;
        copy.resize(expected.size());
        std::size_t n = 0;
        CHECK(dekophony_extract_payload(three.data(), three.size(), &entry, copy.data(), copy.size(), &n)
              == DEKOPHONY_OK);
        CHECK(n == expected.size() && copy == expected);
    }
    // A missing continuation must not consume the following audio syntax.
    const auto cut = skip_frame(data, {data.size() - 3});
    CHECK(dekophony_parse_eac3_frame(cut.data(), cut.size(), &params, nullptr) == DEKOPHONY_ERR_EMDF_TRANSPORT);
    const auto large = make_joc_emdf_container(std::vector<std::uint8_t>(495), id14);
    const auto maximum = skip_frame(large, {511, large.size() - 511});
    CHECK(dekophony_parse_eac3_frame(maximum.data(), maximum.size(), &params, &info) == DEKOPHONY_OK);
    CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK && params.seq_count == 1);
}

// The container layer passes a truncated ID14 payload up as a frame status while
// a broken container transport stays fatal.
void test_eac3_frame_truncated_joc_payload() {
    Id14Spec spec;
    spec.present = true;
    const std::vector<std::uint8_t> oamd(8, 0);
    std::vector<std::uint8_t> joc = make_id14_payload(spec);
    {
        const std::vector<std::uint8_t> frame = make_joc_emdf_container(oamd, joc);
        dekophony_frame_params params{};
        CHECK(dekophony::joc::parse_eac3_frame(frame.data(), frame.size(), &params, nullptr, nullptr)
                  .ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_OK);
    }
    {
        joc.pop_back();
        const std::vector<std::uint8_t> frame = make_joc_emdf_container(oamd, joc);
        dekophony_frame_params params{};
        dekophony::emdf::Container container;
        CHECK(dekophony::joc::parse_eac3_frame(frame.data(), frame.size(), &params, &container,
                                        nullptr)
                  .ok());
        CHECK(params.status == DEKOPHONY_FRAME_STATUS_TRUNCATED);
        CHECK(params.present_mask == 1u);
        CHECK(container.find(dekophony::joc::kIdJoc) != nullptr);
        CHECK(container.find(dekophony::joc::kIdOamd) != nullptr);
    }
    {
        // The same container with a declared length past the buffer is still a
        // transport error, not a frame status.
        joc = make_id14_payload(spec);
        std::vector<std::uint8_t> frame = make_joc_emdf_container(oamd, joc);
        frame[2] = 0x7F;
        frame[3] = 0xFF;
        dekophony_frame_params params{};
        const dekophony::Status status =
            dekophony::joc::parse_eac3_frame(frame.data(), frame.size(), &params, nullptr, nullptr);
        CHECK(!status.ok());
        CHECK(status.code() == DEKOPHONY_ERR_EMDF_TRANSPORT);
    }
}

// Synthetic audio frames driven through the frame-level kernel.
struct FrameCase {
    ejoc_renderer_handle handle = nullptr;
    std::vector<float> bed;
    std::vector<float> lfe;
    std::uint8_t n_bands[EJOC_MAX_OBJECTS] = {};
    std::uint8_t n_dpoints[EJOC_MAX_OBJECTS] = {};
    std::uint8_t slope[EJOC_MAX_OBJECTS] = {};
    std::uint8_t offsets[EJOC_MAX_OBJECTS * EJOC_MAX_DPOINTS] = {};
    std::vector<double> dq;
    std::vector<float> out;

    FrameCase()
        : bed(static_cast<std::size_t>(EJOC_MAX_CORE_CHANNELS) * EJOC_FRAME_SAMPLES, 0.0f),
          lfe(EJOC_FRAME_SAMPLES, 0.0f),
          dq(static_cast<std::size_t>(EJOC_MAX_OBJECTS) * EJOC_MAX_DPOINTS *
                 EJOC_MAX_CORE_CHANNELS * EJOC_MAX_PARAMETER_BANDS,
             0.0),
          out(static_cast<std::size_t>(EJOC_OUTPUT_CHANNELS) * EJOC_FRAME_SAMPLES, 0.0f) {}

    ~FrameCase() {
        if (handle != nullptr) {
            ejoc_renderer_destroy(handle);
        }
    }

    void create() {
        handle = ejoc_renderer_create();
        ejoc_renderer_set_threads(handle, 1);
    }

    static std::size_t dq_index(int object, int point, int channel, int band) {
        return static_cast<std::size_t>(
            (((object * EJOC_MAX_DPOINTS + point) * EJOC_MAX_CORE_CHANNELS + channel) *
                 EJOC_MAX_PARAMETER_BANDS) +
            band);
    }

    float at(int channel, int sample) const {
        return out[static_cast<std::size_t>(channel) * EJOC_FRAME_SAMPLES + sample];
    }

    bool silent_slots(int first_channel, int last_channel) const {
        for (int channel = first_channel; channel <= last_channel; ++channel) {
            for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
                if (at(channel, sample) != 0.0f) {
                    return false;
                }
            }
        }
        return true;
    }

    bool render(std::uint32_t core_channels, std::uint32_t declared_channels,
                std::uint32_t status, std::uint32_t seq, bool has_metadata,
                std::uint32_t object_mask, double clipgain) {
        ejoc_frame_input input{};
        input.struct_size = sizeof(input);
        input.struct_version = EJOC_FRAME_INPUT_VERSION;
        input.bed_planar = bed.data();
        input.lfe = lfe.data();
        input.core_channel_count = core_channels;
        input.declared_core_channels = declared_channels;
        input.phase_shift = 0u;
        input.phase_shift_valid = 1u;
        input.frame_status = status;
        input.seq = seq;
        input.has_metadata = has_metadata ? 1u : 0u;
        input.object_mask = object_mask;
        input.n_bands = n_bands;
        input.n_dpoints = n_dpoints;
        input.slope_idx = slope;
        input.offset_ts = offsets;
        input.dq = dq.data();
        input.clipgain = clipgain;
        input.output_scale = 1.0f;
        input.output16_planar = out.data();
        std::fill(out.begin(), out.end(), 0.0f);
        return ejoc_renderer_render_frame(handle, &input) == 0;
    }
};

void fill_frame_bed(FrameCase* frame, float step, float lfe_value) {
    for (std::uint32_t channel = 0; channel < EJOC_MAX_CORE_CHANNELS; ++channel) {
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame->bed[static_cast<std::size_t>(channel) * EJOC_FRAME_SAMPLES + sample] =
                step * static_cast<float>(channel + 1u);
        }
    }
    for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
        frame->lfe[sample] = lfe_value;
    }
}

bool near(float value, float expected, float tolerance) {
    return std::fabs(value - expected) <= tolerance;
}

void test_joc_reconstruction_threads() {
    FrameCase frame;
    frame.handle = ejoc_renderer_create();
    CHECK(frame.handle != nullptr);
    if (!frame.handle) { return; }
    CHECK(ejoc_renderer_thread_count(frame.handle) == 1u);

    // Make every object active with a different gain, so a missing or
    // misrouted job cannot be hidden by the other planes.
    constexpr std::uint32_t all_objects = (1u << EJOC_MAX_OBJECTS) - 1u;
    for (int i = 0; i < EJOC_MAX_OBJECTS; ++i) {
        frame.n_bands[i] = 1;
        frame.n_dpoints[i] = 1;
        frame.dq[FrameCase::dq_index(i, 0, 0, 0)] = (i + 1) / 16.0;
    }
    std::uint32_t seq = 0;
    float previous = 0.0f;
    for (const auto requested : {2u, 4u, 8u, 16u, 1u}) {
        CHECK(ejoc_renderer_set_threads(frame.handle, requested) == 0);
        CHECK(ejoc_renderer_thread_count(frame.handle) == std::min<std::uint32_t>(requested, EJOC_MAX_OBJECTS));
        // Change the worker count between consecutive frames. The delayed
        // LFE marker must survive, even when returning to the caller alone.
        const float impulse = static_cast<float>(++seq) / 8.0f;
        frame.bed[0] = impulse;
        frame.lfe.back() = impulse;
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, EJOC_FRAME_STATUS_OK,
                           seq, true, all_objects, 1.0));
        CHECK(near(frame.at(0, DEKOPHONY_LFE_DELAY_SAMPLES - 1), previous, 1e-6f));
        for (int i = 0; i < EJOC_MAX_OBJECTS; ++i) {
            const float expected = impulse * static_cast<float>(i + 1) / 16.0f;
            CHECK(near(frame.at(i + 1, DEKOPHONY_LFE_DELAY_SAMPLES), expected, 2e-4f));
        }
        previous = impulse;
    }
}

void test_joc_lfe_clipgain_ramp() {
    FrameCase frame;
    frame.create();
    fill_frame_bed(&frame, 0.01f, 0.1f);
    // First frame: gain 1, the delay ring is empty.
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 0u, 1.0));
    for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
        CHECK(frame.at(0, sample) == 0.0f);
    }
    for (int sample = DEKOPHONY_LFE_DELAY_SAMPLES; sample < EJOC_FRAME_SAMPLES; ++sample) {
        CHECK(frame.at(0, sample) == 0.1f);
    }
    // Second frame: gain 2 ramps over the frame-local first 256 samples before the
    // delay; the read-out of the first frame is untouched by the new gain.
    frame.lfe.assign(EJOC_FRAME_SAMPLES, 0.2f);
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 2u, true, 0u, 2.0));
    for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
        CHECK(frame.at(0, sample) == 0.1f);
    }
    for (int input = 0; input < static_cast<int>(EJOC_FRAME_SAMPLES) - static_cast<int>(DEKOPHONY_LFE_DELAY_SAMPLES); ++input) {
        const double gain = input < 256
                                ? 1.0 + static_cast<double>(input) * ((2.0 - 1.0) / 256.0)
                                : 2.0;
        const double scaled = static_cast<double>(frame.lfe[static_cast<std::size_t>(input)]) *
                              gain;
        const double clipped = scaled < -1.0 ? -1.0 : (scaled > 1.0 ? 1.0 : scaled);
        CHECK(frame.at(0, DEKOPHONY_LFE_DELAY_SAMPLES + input) ==
              static_cast<float>(clipped));
    }
    // A held frame (invalid status while normal) reuses the held clipgain: the
    // analysis scalar was 2, so the LFE gain stays 2 with no new ramp.
    frame.lfe.assign(EJOC_FRAME_SAMPLES, 0.3f);
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 5u, 3u, true, 0u, 2.0));
    for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
        CHECK(frame.at(0, sample) == 0.4f);
    }
    for (int sample = DEKOPHONY_LFE_DELAY_SAMPLES; sample < EJOC_FRAME_SAMPLES; ++sample) {
        CHECK(frame.at(0, sample) == 0.6f);
    }
}

void test_joc_passthrough_8_plane_layout() {
    // 5-channel core: pipeline contract puts LFE in slot 0 and L,R,C,Ls,Rs in
    // slots 1..5; slots 6..7 stay zero.
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.1f, 0.25f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u, false,
                           0u, 1.0));
        float expected[8] = {};
        expected[0] = frame.lfe[0];
        for (int channel = 0; channel < 5; ++channel) {
            expected[1 + channel] =
                frame.bed[static_cast<std::size_t>(channel) * EJOC_FRAME_SAMPLES];
        }
        for (int channel = 0; channel < 8; ++channel) {
            for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
                CHECK(frame.at(channel, sample) == 0.0f);
            }
            for (int sample = DEKOPHONY_LFE_DELAY_SAMPLES; sample < EJOC_FRAME_SAMPLES; ++sample) {
                CHECK(frame.at(channel, sample) == expected[channel]);
            }
        }
        CHECK(frame.silent_slots(8, EJOC_OUTPUT_CHANNELS - 1));
        // The 8-plane history is kept every frame: the next passthrough frame
        // reads the previous frame's last 1217 samples in the same slot order.
        fill_frame_bed(&frame, 0.05f, 0.125f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u, false,
                           0u, 1.0));
        float previous[8] = {};
        float current[8] = {};
        current[0] = frame.lfe[0];
        for (int channel = 0; channel < 5; ++channel) {
            current[1 + channel] =
                frame.bed[static_cast<std::size_t>(channel) * EJOC_FRAME_SAMPLES];
        }
        previous[0] = 0.25f;
        previous[1] = 0.1f;
        previous[2] = 0.2f;
        previous[3] = 0.3f;
        previous[4] = 0.4f;
        previous[5] = 0.5f;
        for (int channel = 0; channel < 8; ++channel) {
            for (int sample = 0; sample < DEKOPHONY_LFE_DELAY_SAMPLES; ++sample) {
                CHECK(frame.at(channel, sample) == previous[channel]);
            }
            for (int sample = DEKOPHONY_LFE_DELAY_SAMPLES; sample < EJOC_FRAME_SAMPLES; ++sample) {
                CHECK(frame.at(channel, sample) == current[channel]);
            }
        }
    }
    // 7-channel core: LFE stays in slot 0, L,R,C,Ls,Rs in slots 1..5, and the
    // extra pair is written to slots 6 and 7.
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.01f, 0.07f);
        CHECK(frame.render(EJOC_MAX_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u,
                           false, 0u, 1.0));
        float expected[8] = {};
        expected[0] = frame.lfe[0];
        for (int channel = 0; channel < 7; ++channel) {
            expected[1 + channel] =
                frame.bed[static_cast<std::size_t>(channel) * EJOC_FRAME_SAMPLES];
        }
        for (int channel = 0; channel < 8; ++channel) {
            for (int sample = DEKOPHONY_LFE_DELAY_SAMPLES; sample < EJOC_FRAME_SAMPLES; ++sample) {
                CHECK(frame.at(channel, sample) == expected[channel]);
            }
        }
        CHECK(frame.silent_slots(8, EJOC_OUTPUT_CHANNELS - 1));
    }
}

// One present object that passes core channel 0 through with an all-ones matrix,
// so normal rendering produces a non-zero object slot and every other mode does
// not.
void configure_passthrough_object(FrameCase* frame) {
    frame->n_bands[0] = 1;
    frame->n_dpoints[0] = 1;
    frame->dq[FrameCase::dq_index(0, 0, 0, 0)] = 1.0;
}

float object_peak(const FrameCase& frame, int object_channel) {
    float peak = 0.0f;
    for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
        peak = std::max(peak, std::fabs(frame.at(object_channel, sample)));
    }
    return peak;
}

void test_joc_no_metadata_midstream_holds() {
    // A frame without JOC metadata in the middle of a JOC stream is a damaged
    // frame, not "no objects": it holds the previous matrices instead of
    // publishing the core planes.  Before the compatibility change every such
    // frame went through Passthrough, which produced a step at the frame
    // boundary and a second one when the metadata came back.
    {
        FrameCase frame;
        frame.create();
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame.bed[static_cast<std::size_t>(sample)] =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
        }
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 0u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u, false,
                           0u, 1.0));
        // Held: the object slot keeps rendering from the previous matrix.
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        // The next valid frame resumes normally.
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
    }
    // A stream that has not rendered a valid frame yet keeps the passthrough:
    // the core planes are all there is (plain E-AC-3, or a late first JOC frame).
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.1f, 0.25f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u, false,
                           0u, 1.0));
        CHECK(frame.silent_slots(8, EJOC_OUTPUT_CHANNELS - 1));
        CHECK(!frame.silent_slots(0, 7));
    }
}

void test_joc_frame_state_machine() {
    // seq 0 on the first frame is not a hard cut, and a mismatch later is.
    {
        FrameCase frame;
        frame.create();
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame.bed[static_cast<std::size_t>(sample)] =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
        }
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 0u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        // Expected seq becomes 1; seq 2 is a mismatch -> hard cut publishes zeros.
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 2u, true, 1u, 1.0));
        CHECK(frame.silent_slots(0, EJOC_OUTPUT_CHANNELS - 1));
        // The next valid frame resyncs and renders normally again.
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 3u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        // A seq that restarts at 0 is a hard cut as well.
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 0u, true, 1u, 1.0));
        CHECK(frame.silent_slots(0, EJOC_OUTPUT_CHANNELS - 1));
    }
    // A frame without JOC metadata mid-stream holds the active matrices while
    // keeping slots 8..15 silent and advancing LFE normally.
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.1f, 0.2f);
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, 0u, EJOC_FRAME_STATUS_NO_METADATA, 0u, false,
                           1u, 1.0));
        CHECK(frame.silent_slots(8, EJOC_OUTPUT_CHANNELS - 1));
        CHECK(frame.at(0, EJOC_FRAME_SAMPLES - 1) != 0.0f);
    }
    // Invalid frames hold the previous matrices; after six of them the state
    // machine stays in hold and a valid frame still resyncs.
    {
        FrameCase frame;
        frame.create();
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame.bed[static_cast<std::size_t>(sample)] =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
        }
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        for (int invalid = 0; invalid < 6; ++invalid) {
            CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 5u, 2u, true, 1u, 1.0));
            CHECK(object_peak(frame, 1) > 1.0e-3f);
        }
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 100u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
    }
    // A declared core-channel-count change is a hard cut that clears the LFE
    // ring: the next frame reads only the samples written after the change.
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.1f, 0.1f);
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        frame.lfe.assign(EJOC_FRAME_SAMPLES, 0.5f);
        // The frame that declares the change keeps its own clipgain (2.0) even
        // though it renders as a hard cut: it clears the LFE ring and refills it
        // with the new gain before the next frame reads it out.
        CHECK(frame.render(EJOC_MAX_CORE_CHANNELS, EJOC_MAX_CORE_CHANNELS, 0u, 2u, true, 1u,
                           2.0));
        CHECK(frame.silent_slots(0, EJOC_OUTPUT_CHANNELS - 1));
        CHECK(frame.render(EJOC_MAX_CORE_CHANNELS, EJOC_MAX_CORE_CHANNELS, 0u, 3u, true, 1u,
                           1.0));
        CHECK(near(frame.at(0, 0), 1.0f, 1.0e-6f));
        CHECK(near(frame.at(0, DEKOPHONY_LFE_DELAY_SAMPLES), 1.0f, 1.0e-6f));
        // Samples past the 256-sample ramp use the frame's own gain again.
        CHECK(near(frame.at(0, DEKOPHONY_LFE_DELAY_SAMPLES + 300), 0.5f, 1.0e-6f));
    }
}

// The truncated-frame status is a JOC parse status, so the kernel accepts it and
// renders through the invalid-frame path: the previous matrices are held, the
// frame produces its 1536 samples, and the next valid frame resynchronises.
void test_joc_truncated_frame_holds_previous_matrix() {
    FrameCase frame;
    frame.create();
    for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
        frame.bed[static_cast<std::size_t>(sample)] =
            static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
    }
    configure_passthrough_object(&frame);
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
    CHECK(object_peak(frame, 1) > 1.0e-3f);
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, DEKOPHONY_FRAME_STATUS_TRUNCATED, 2u,
                       true, 1u, 1.0));
    CHECK(object_peak(frame, 1) > 1.0e-3f);
    CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 3u, true, 1u, 1.0));
    CHECK(object_peak(frame, 1) > 1.0e-3f);
}

void test_joc_no_previous_interpolation() {
    auto prepare = [](FrameCase* frame) {
        frame->create();
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame->bed[static_cast<std::size_t>(sample)] =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
        }
        frame->n_bands[0] = 1;
        frame->dq[FrameCase::dq_index(0, 0, 0, 0)] = 0.0;
    };

    // A two-data-point frame without previous state keeps dp0 in the first half
    // and still interpolates dp0 -> dp1 in the second half, exactly like the
    // same frame with a previous state equal to dp0.
    {
        FrameCase with_previous;
        prepare(&with_previous);
        with_previous.n_dpoints[0] = 1;
        CHECK(with_previous.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u,
                                   1.0));

        FrameCase without_previous;
        prepare(&without_previous);
        CHECK(without_previous.render(EJOC_CORE_CHANNELS, 0u,
                                      EJOC_FRAME_STATUS_NO_METADATA, 0u, false, 1u, 1.0));

        for (FrameCase* frame : {&with_previous, &without_previous}) {
            frame->n_dpoints[0] = 2;
            frame->dq[FrameCase::dq_index(0, 0, 0, 0)] = 0.0;
            frame->dq[FrameCase::dq_index(0, 1, 0, 0)] = 1.0;
            CHECK(frame->render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 2u, true, 1u,
                                1.0));
        }
        CHECK(with_previous.out == without_previous.out);
    }
    // A single data point without previous state is a hard cut, not a fade from
    // zero: the same target with a previous state of zero ramps instead.
    {
        FrameCase with_previous;
        prepare(&with_previous);
        with_previous.n_dpoints[0] = 1;
        CHECK(with_previous.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u,
                                   1.0));

        FrameCase without_previous;
        prepare(&without_previous);
        CHECK(without_previous.render(EJOC_CORE_CHANNELS, 0u,
                                      EJOC_FRAME_STATUS_NO_METADATA, 0u, false, 1u, 1.0));

        for (FrameCase* frame : {&with_previous, &without_previous}) {
            frame->n_dpoints[0] = 1;
            frame->dq[FrameCase::dq_index(0, 0, 0, 0)] = 1.0;
            CHECK(frame->render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 2u, true, 1u,
                                1.0));
        }
        CHECK(with_previous.out != without_previous.out);
    }
    // An object that disappears keeps being published as an all-zero matrix:
    // the synthesis state still advances, so only the window tail of the
    // preceding frame is left in the object slot.
    {
        FrameCase frame;
        frame.create();
        fill_frame_bed(&frame, 0.1f, 0.1f);
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 2u, true, 0u, 1.0));
        for (int sample = 640; sample < EJOC_FRAME_SAMPLES; ++sample) {
            CHECK(frame.at(1, sample) == 0.0f);
        }
    }
}

// The binaural position timeline consumes the full OAMD frame state: multi-block
// payloads and programmes past the 16-slot legacy view are scheduled instead of
// being rejected, and a renderer with a different source count can read more
// tracks than the fifteen JOC object sources.
void test_binaural_timeline_full_frame_state() {
    // Two position blocks in one object element (dynamic_object_only=1, lfe_present=0):
    // track 0 maps to OAMD object 0 rather than skipping it.
    const std::vector<std::uint8_t> multiblock = from_hex("0104600800450132831d6a00");
    dekophony::oamd::OamdUpdate update;
    CHECK(dekophony::oamd::parse_id11_state(multiblock.data(), multiblock.size(), &update).ok());
    CHECK(update.has_frame_state);
    CHECK(update.frame_state.block_count == 2);
    dekophony::timeline::OamdPositionTimeline timeline;
    CHECK(timeline.submit_update(update.frame_state, 0, 0, 1473, 0).ok());
    CHECK(timeline.initialized());
    CHECK(timeline.payload_count() == 1);
    double positions[dekophony::timeline::kTimelineObjects][3] = {};
    CHECK(timeline.positions_at(0, &positions[0][0], dekophony::timeline::kTimelineObjects).ok());
    double expected_x = 0.0;
    double expected_y = 0.0;
    double expected_z = 0.0;
    dekophony::geometry::q_to_adm_xyz(6342, 21141, 0, &expected_x, &expected_y, &expected_z);
    CHECK(std::fabs(positions[0][0] - expected_x) < 1e-12);
    CHECK(std::fabs(positions[0][1] - expected_y) < 1e-12);
    CHECK(std::fabs(positions[0][2] - expected_z) < 1e-12);

    // ADM TrajectoryBuilder uses the same non-LFE mapping when lfe_present=0.
    adm::TrajectoryBuilder adm_tracks;
    dekophony::audio::ObjectAudioFrame adm_frame;
    adm_frame.object_count = update.frame_state.object_count;
    adm_frame.metadata = update.frame_state;
    adm_tracks.submit_frame(adm_frame);
    std::vector<adm::Track> built_tracks;
    CHECK(adm_tracks.build(1536, atmos::TrajectoryMode::Compact, &built_tracks).ok());
    CHECK(!built_tracks.empty() && !built_tracks[0].blocks.empty());
    CHECK(std::fabs(built_tracks[0].blocks[0].x - expected_x) < 1e-12);
    CHECK(std::fabs(built_tracks[0].blocks[0].y - expected_y) < 1e-12);
    CHECK(std::fabs(built_tracks[0].blocks[0].z - expected_z) < 1e-12);

    // Seventeen pure-dynamic declared objects (lfe_present=0): the timeline grows
    // to 17 tracks so none of the dynamic objects are dropped.
    const char* many_objects_hex =
        "21044E600022A29808054530100A8A60201514C0402A29808054530100A8A60201514C040"
        "2A29808054530100A8A60201514C0402A29808054530100A8A60201514C0402A2980800";
    const std::vector<std::uint8_t> many_objects = from_hex(many_objects_hex);
    dekophony::oamd::OamdUpdate many;
    CHECK(dekophony::oamd::parse_id11_state(many_objects.data(), many_objects.size(), &many).ok());
    CHECK(many.frame_state.object_count == 17);
    dekophony::timeline::OamdPositionTimeline wide;
    CHECK(wide.submit_update(many.frame_state, 0, 0, 1473, 0).ok());
    CHECK(wide.object_count() == 17);
    double wide_positions[17][3] = {};
    CHECK(wide.positions_at(0, &wide_positions[0][0], 17).ok());
    CHECK(wide.positions_at(0, &wide_positions[0][0], 18).code() ==
          DEKOPHONY_ERR_INVALID_ARGUMENT);

    // Pure-dynamic two-object payload (lfe_present=0): track 0 receives object 0's
    // coordinates (qx=10570) rather than shifting to object 1.
    const std::vector<std::uint8_t> single = from_hex("0304680004545313880D45301000");
    dekophony::oamd::OamdUpdate parsed;
    CHECK(dekophony::oamd::parse_id11_state(single.data(), single.size(), &parsed).ok());
    dekophony::timeline::OamdPositionTimeline full;
    CHECK(full.submit_update(parsed.frame_state, 0, 0, 1473, 0).ok());
    double frame_position[3] = {};
    CHECK(full.positions_at(0, frame_position, 1).ok());
    double single_x = 0.0;
    double single_y = 0.0;
    double single_z = 0.0;
    dekophony::geometry::q_to_adm_xyz(parsed.frame_state.objects[0].blocks[0].render.qx,
                                parsed.frame_state.objects[0].blocks[0].render.qy, 0,
                                &single_x, &single_y, &single_z);
    CHECK(std::fabs(frame_position[0] - single_x) < 1e-12);
    CHECK(std::fabs(frame_position[1] - single_y) < 1e-12);
}

// A core channel-count change occurring on a NO_METADATA (status 8) or
// TRUNCATED (status 7) frame must still force a one-frame hard cut so the next
// valid frame fades in from zero instead of interpolating old-layout matrices.
void test_joc_layout_change_on_hold_frame() {
    for (const std::uint32_t middle_status :
         {static_cast<std::uint32_t>(EJOC_FRAME_STATUS_NO_METADATA),
          static_cast<std::uint32_t>(DEKOPHONY_FRAME_STATUS_TRUNCATED)}) {
        const bool middle_has_meta = (middle_status != EJOC_FRAME_STATUS_NO_METADATA);
        FrameCase actual;
        actual.create();
        FrameCase reference;
        reference.create();

        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            const float tone =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.07));
            actual.bed[static_cast<std::size_t>(sample)] = tone;
            reference.bed[static_cast<std::size_t>(sample)] = tone;
        }
        configure_passthrough_object(&actual);
        configure_passthrough_object(&reference);

        // Frame 0: 5-lane valid frame establishes non-zero prev_matrix_[0].
        CHECK(actual.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(reference.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(actual, 1) > 1.0e-3f);

        // Frame 1: 7-lane frame with NO_METADATA or TRUNCATED (actual) vs normal
        // 7-lane status 0 -> status 9 hard cut (reference).
        CHECK(actual.render(EJOC_MAX_CORE_CHANNELS,
                            middle_has_meta ? EJOC_MAX_CORE_CHANNELS : 0u, middle_status, 2u,
                            middle_has_meta, middle_has_meta ? 1u : 0u, 1.0));
        CHECK(reference.render(EJOC_MAX_CORE_CHANNELS, EJOC_MAX_CORE_CHANNELS, 0u, 2u, true, 1u,
                               1.0));
        CHECK(actual.silent_slots(0, EJOC_OUTPUT_CHANNELS - 1));
        CHECK(reference.silent_slots(0, EJOC_OUTPUT_CHANNELS - 1));

        // Frame 2: 7-lane valid frame must fade in identically from zero in both.
        CHECK(actual.render(EJOC_MAX_CORE_CHANNELS, EJOC_MAX_CORE_CHANNELS, 0u, 3u, true, 1u, 1.0));
        CHECK(reference.render(EJOC_MAX_CORE_CHANNELS, EJOC_MAX_CORE_CHANNELS, 0u, 3u, true, 1u,
                               1.0));
        CHECK(object_peak(actual, 1) > 1.0e-3f);
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            CHECK(std::fabs(actual.at(1, sample) - reference.at(1, sample)) < 1e-6f);
        }
    }

    // OBJECTS_CLAMPED remains an invalid frame status and holds mid-stream.
    {
        FrameCase frame;
        frame.create();
        for (int sample = 0; sample < EJOC_FRAME_SAMPLES; ++sample) {
            frame.bed[static_cast<std::size_t>(sample)] =
                static_cast<float>(0.2 * std::sin(static_cast<double>(sample) * 0.05));
        }
        configure_passthrough_object(&frame);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS, 0u, 1u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
        CHECK(frame.render(EJOC_CORE_CHANNELS, EJOC_CORE_CHANNELS,
                           DEKOPHONY_FRAME_STATUS_OBJECTS_CLAMPED, 2u, true, 1u, 1.0));
        CHECK(object_peak(frame, 1) > 1.0e-3f);
    }
}

std::vector<std::uint8_t> wrap_eac3_51(const std::vector<std::uint8_t>& emdf) {
    const std::size_t total = ((8u + emdf.size() + 1u) / 2u) * 2u;
    const std::uint16_t frmsiz = static_cast<std::uint16_t>(total / 2u - 1u);
    std::vector<std::uint8_t> out;
    out.reserve(total);
    out.push_back(0x0Bu);
    out.push_back(0x77u);
    out.push_back(static_cast<std::uint8_t>((frmsiz >> 8) & 0x07u));
    out.push_back(static_cast<std::uint8_t>(frmsiz & 0xFFu));
    out.push_back(0x3Fu);  // 48kHz, 6 blocks, acmod=7 (5ch), lfeon=1
    out.push_back(0x80u);  // bsid=16 (E-AC-3)
    out.push_back(0x00u);
    out.push_back(0x00u);
    out.insert(out.end(), emdf.begin(), emdf.end());
    out.resize(total, 0u);
    return out;
}

void test_metadata_frame_count() {
    const auto core = wrap_eac3_51({});
    auto metadata = wrap_eac3_51(make_joc_emdf_container(
        from_hex("0304680004545313880D45301000"), make_id14_payload(Id14Spec{})));
    dekophony_task_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    config.input_path = "test_metadata_count.ec3";
    config.output_path = "test_metadata_count.wav";
    config.metadata_json_path = "test_metadata_count.json";
    config.operation = DEKOPHONY_OP_ADM_BWF;
    config.flags = DEKOPHONY_TASK_F_METADATA_ONLY | DEKOPHONY_TASK_F_QUIET;
    for (bool dependent : {false, true}) {
        if (dependent) { metadata[2] |= 0x40u; }  // strmtyp = 1
        {
            auto file = dekophony::fs_utf8::open_output(config.input_path);
            for (int i = 0; i < 4; ++i) {
                if (dependent) { file.write(reinterpret_cast<const char*>(core.data()), core.size()); }
                file.write(reinterpret_cast<const char*>(metadata.data()), metadata.size());
            }
            CHECK(file.good());
        }
        for (const unsigned limit : {0u, 3u}) {
            config.duration_frames = limit;
            dekophony_task_result result{};
            auto decoder = dekophony::decoder::make_default_decoder();
            CHECK(dekophony::task::run(config, nullptr, &result, *decoder).ok());
            const auto expected = limit ? limit : 4u;
            CHECK(result.input_frames == expected);
            CHECK(result.oamd_payloads == expected);
            auto file = dekophony::fs_utf8::open_input(config.metadata_json_path);
            using Iter = std::istreambuf_iterator<char>;
            const std::string json(Iter{file}, Iter{});
            std::vector<dekophony::json::Member> fields;
            std::string error;
            CHECK(dekophony::json::parse_object(json, &fields, &error));
            auto check_number = [&](const char* key, double expected_value) {
                const auto* member = dekophony::json::find(fields, key);
                double value = 0;
                CHECK(member && dekophony::json::as_number(*member, &value));
                CHECK(value == expected_value);
            };
            check_number("frames", expected);
            check_number("oamd_payloads", expected);
            check_number("objects_mean", 1.0);
        }
    }
    CHECK(dekophony::fs_utf8::remove(config.input_path) == 0);
    CHECK(dekophony::fs_utf8::remove(config.metadata_json_path) == 0);
}

// Supply the CLI's file task with a decoder that generates PCM in memory.
void test_injected_pcm_decoder() {
    struct Pulse final : dekophony::decoder::Decoder {
        bool opened = false;
        unsigned frames = 0;
        dekophony::Status open(const dekophony::decoder::DecodeRequest& request) override {
            if (request.frame_count != 1 || request.layout != dekophony::audio::CoreLayout::Surround51) {
                return dekophony::Status::fail(DEKOPHONY_ERR_INPUT_FORMAT, "test", "unexpected request");
            }
            opened = true;
            frames = 0;
            return dekophony::Status::success();
        }
        dekophony::Status read(dekophony::audio::CorePcmFrame& out, bool& eof) override {
            if (!opened) { return dekophony::Status::fail(DEKOPHONY_ERR_STATE, "test", "closed"); }
            eof = frames != 0;
            if (!eof) {
                out.layout = dekophony::audio::CoreLayout::Surround51;
                out.pts_samples = 0;
                out.interleaved.assign(6 * dekophony::audio::kFrameSamples, 0.0f);
                out.interleaved[3] = 0.25f;
                ++frames;
            }
            return dekophony::Status::success();
        }
        void close() override { opened = false; }
    } decoder;

    const auto bytes = wrap_eac3_51(make_joc_emdf_container(
        from_hex("0304680004545313880D45301000"), make_id14_payload(Id14Spec{})));
    dekophony_task_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    config.input_path = "test_injected_pcm.ec3";
    config.output_path = "test_injected_pcm.wav";
    config.operation = DEKOPHONY_OP_ADM_BWF;
    config.flags = DEKOPHONY_TASK_F_QUIET | DEKOPHONY_TASK_F_KEEP_INTERMEDIATE;
    {
        auto input = dekophony::fs_utf8::open_output(config.input_path);
        input.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        CHECK(input.good());
    }
    dekophony_task_result result{};
    const auto check_main_file = [&] {
        auto file = dekophony::fs_utf8::open_input(config.output_path);
        const std::string data((std::istreambuf_iterator<char>(file)), {});
        CHECK(!data.empty() && data.size() == result.output_file_bytes);
        CHECK(dekophony::crypto::sha256_hex(data.data(), data.size()) == result.output_sha256);
    };
    CHECK(dekophony::task::run(config, nullptr, &result, decoder).ok());
    CHECK(decoder.frames == 1 && !decoder.opened);
    check_main_file();  // Includes the finalized RF64 sizes and metadata.
    CHECK(result.input_frames == 1 && result.output_samples == DEKOPHONY_FRAME_SAMPLES);
    CHECK(result.oamd_payloads == 1);
    CHECK(result.output_peak == 0.25 && result.output_over_unity_values == 0);
    // Check the interleaved object output itself, including the reference delay.
    const std::string raw = std::string(config.output_path) + ".objects16.f32le";
    {
        auto output = dekophony::fs_utf8::open_input(raw);
        std::vector<float> pcm(16 * DEKOPHONY_FRAME_SAMPLES);
        output.read(reinterpret_cast<char*>(pcm.data()), pcm.size() * sizeof(float));
        CHECK(output.good());
        CHECK(pcm[16 * 1217] == 0.25f);
        CHECK(std::count(pcm.begin(), pcm.end(), 0.0f) == 16 * DEKOPHONY_FRAME_SAMPLES - 1);
    }
    CHECK(dekophony::fs_utf8::remove(raw) == 0);
    CHECK(dekophony::fs_utf8::remove(config.output_path) == 0);

    // The same injected decoder drives the DAMF path. The 0.1 bed puts
    // the unchanged LFE impulse on the first CAF track.
    config.operation = DEKOPHONY_OP_DAMF;
    config.output_path = "test_injected_pcm.atmos";
    config.flags = DEKOPHONY_TASK_F_QUIET;
    CHECK(dekophony::task::run(config, nullptr, &result, decoder).ok());
    check_main_file();  // DAMF reports the manifest only.
    CHECK(decoder.frames == 1 && !decoder.opened);
    CHECK(result.output_samples == DEKOPHONY_FRAME_SAMPLES && result.t_render_dsp == 0.0);
    CHECK(result.oamd_payloads == 1);
    const std::string damf = config.output_path;
    {
        auto caf = dekophony::fs_utf8::open_input(damf + ".audio");
        caf.seekg(68 + 1217 * 16 * 3);
        CHECK(caf.get() == 0x1f && caf.get() == 0xff && caf.get() == 0xff);
    }
    CHECK(dekophony::fs_utf8::remove(damf + ".audio") == 0);
    CHECK(dekophony::fs_utf8::remove(damf + ".metadata") == 0);
    CHECK(dekophony::fs_utf8::remove(damf) == 0);

    // Drive the same pulse above full scale. The master must ignore the WAV
    // abort policy, preserve the raw signal and report the actual reduction.
    config.gain_db = 20.0 * std::log10(8.0);
    config.flags |= DEKOPHONY_TASK_F_KEEP_INTERMEDIATE | DEKOPHONY_TASK_F_SKIP_SHA256;
    config.clip_action = DEKOPHONY_CLIP_ABORT;
    std::string notice;
    dekophony_event_sink sink{};
    sink.struct_size = sizeof(sink);
    sink.user = &notice;
    sink.callback = [](void* user, const dekophony_event* event) {
        if (event->type == DEKOPHONY_EV_WARNING) { *static_cast<std::string*>(user) += event->message; }
    };
    atmos::Statistics levels;
    CHECK(dekophony::task::run(config, &sink, &result, decoder, &levels).ok());
    CHECK(result.output_sha256[0] == '\0' && result.output_file_bytes > 0);
    CHECK(levels.input_peak == 2.0 && std::abs(levels.attenuation_db - 6.12059991328) < 1e-9);
    CHECK(std::abs(result.output_peak - 0.988553095) < 1e-7 && result.output_over_unity_values == 0);
    CHECK(notice.find("6.121 dB") != std::string::npos && notice.find("-0.100 dBFS") != std::string::npos);
    std::string report;
    CHECK(dekophony::task::result_to_json(result, &report, &levels).ok());
    std::vector<dekophony::json::Member> fields;
    std::string parse_error;
    CHECK(dekophony::json::parse_object(report, &fields, &parse_error));
    const auto* peak = dekophony::json::find(fields, "master_input_peak");
    const auto* attenuation = dekophony::json::find(fields, "master_attenuation_db");
    double value = 0;
    CHECK(peak && dekophony::json::as_number(*peak, &value) && value == levels.input_peak);
    CHECK(attenuation && dekophony::json::as_number(*attenuation, &value) &&
          std::abs(value - levels.attenuation_db) < 1e-8);
    const auto raw_damf = damf + ".objects16.f32le";
    {
        auto input = dekophony::fs_utf8::open_input(raw_damf);
        input.seekg(16 * 1217 * sizeof(float));
        float impulse = 0;
        input.read(reinterpret_cast<char*>(&impulse), sizeof(impulse));
        CHECK(input.good() && impulse == 2.0f);
    }
    CHECK(dekophony::fs_utf8::remove(raw_damf) == 0);
    CHECK(dekophony::fs_utf8::remove(damf + ".audio") == 0);
    CHECK(dekophony::fs_utf8::remove(damf + ".metadata") == 0);
    CHECK(dekophony::fs_utf8::remove(damf) == 0);
    // The shared-library file API must preserve these measurements without
    // appending fields to the caller's result buffer or retaining them in TLS.
    config.bed_path = "test_injected_pcm.f32le";
    config.flags = DEKOPHONY_TASK_F_QUIET;
    {
        std::vector<float> pcm(6 * DEKOPHONY_FRAME_SAMPLES);
        pcm[3] = 0.25f;
        auto file = dekophony::fs_utf8::open_output(config.bed_path);
        file.write(reinterpret_cast<const char*>(pcm.data()), pcm.size() * sizeof(float));
        CHECK(file.good());
    }
    auto collect = [](void* user, const char* json, std::size_t bytes) {
        CHECK(json && bytes == std::strlen(json));
        static_cast<std::string*>(user)->append(json, bytes);
    };
    report.clear();
    CHECK(dekophony_task_execute_with_report(&config, nullptr, &result, collect, &report) == DEKOPHONY_OK);
    CHECK(result.struct_size == sizeof(result) && result.struct_version == DEKOPHONY_TASK_RESULT_VERSION);
    fields.clear();
    CHECK(dekophony::json::parse_object(report, &fields, &parse_error));
    const auto* measured = dekophony::json::find(fields, "master_attenuation_db");
    CHECK(measured && dekophony::json::as_number(*measured, &value) &&
          std::abs(value - levels.attenuation_db) < 1e-8);
    CHECK(dekophony::fs_utf8::remove(damf + ".audio") == 0);
    CHECK(dekophony::fs_utf8::remove(damf + ".metadata") == 0);
    CHECK(dekophony::fs_utf8::remove(damf) == 0);
    CHECK(dekophony::fs_utf8::remove(config.bed_path) == 0);
    CHECK(dekophony::fs_utf8::remove(config.input_path) == 0);
    report.clear();
    CHECK(dekophony_task_execute_with_report(&config, nullptr, nullptr, collect, &report) ==
          DEKOPHONY_ERR_INVALID_CONFIG);
    fields.clear();
    CHECK(dekophony::json::parse_object(report, &fields, &parse_error));
    CHECK(!dekophony::json::find(fields, "master_attenuation_db"));
    CHECK(std::strlen(dekophony_last_error_detail()) != 0);
}

// A truncated leading ID14 payload whose dmx_config_idx disagrees with the
// core substream must not decide the bed plan or fail the stream; once a
// complete JOC frame arrives, the stream resolves the layout from it.
void test_stream_truncated_leading_frame_defers_bed_plan() {
    const std::vector<std::uint8_t> valid_oamd = from_hex("0304680004545313880D45301000");
    // Frame 0: truncated ID14 claiming dmx_config_idx=4 (7ch) inside a 5.1 core.
    Id14Spec bad_spec;
    bad_spec.dmx_config_idx = 4u;  // 7ch (mismatch with 5.1 core!)
    bad_spec.present = true;
    std::vector<std::uint8_t> bad_joc = make_id14_payload(bad_spec);
    bad_joc.pop_back();  // truncate inside joc_data (keeps 30-bit fixed header intact)
    const std::vector<std::uint8_t> frame0 =
        wrap_eac3_51(make_joc_emdf_container(valid_oamd, bad_joc));

    // Frame 1: complete ID14 with dmx_config_idx=3 (5ch, matches 5.1 core).
    Id14Spec good_spec;
    good_spec.dmx_config_idx = 3u;
    good_spec.present = true;
    const std::vector<std::uint8_t> good_joc = make_id14_payload(good_spec);
    const std::vector<std::uint8_t> frame1 =
        wrap_eac3_51(make_joc_emdf_container(valid_oamd, good_joc));

    dekophony_stream_config cfg{};
    cfg.struct_size = sizeof(cfg);
    cfg.struct_version = DEKOPHONY_ABI_VERSION;
    cfg.input = DEKOPHONY_STREAM_IN_EAC3;
    cfg.output = DEKOPHONY_STREAM_OUT_PCM_OBJECTS16;
    dekophony_stream* stream = nullptr;
    CHECK(dekophony_stream_create(&cfg, &stream) == DEKOPHONY_OK);
    CHECK(stream != nullptr);

    auto push_eac3_buf = [&](const std::vector<std::uint8_t>& bytes) {
        dekophony_stream_buffer buf{};
        buf.struct_size = sizeof(buf);
        buf.struct_version = DEKOPHONY_ABI_VERSION;
        buf.kind = DEKOPHONY_STREAM_IN_EAC3;
        buf.bytes = bytes.data();
        buf.byte_count = static_cast<std::uint32_t>(bytes.size());
        return dekophony_stream_push(stream, &buf, nullptr, nullptr);
    };
    CHECK(push_eac3_buf(frame0) == DEKOPHONY_OK);
    CHECK(push_eac3_buf(frame1) == DEKOPHONY_OK);
    std::vector<float> bed6(static_cast<std::size_t>(DEKOPHONY_FRAME_SAMPLES) * 6u * 2u, 0.1f);
    {
        dekophony_stream_buffer buf{};
        buf.struct_size = sizeof(buf);
        buf.struct_version = DEKOPHONY_ABI_VERSION;
        buf.kind = DEKOPHONY_STREAM_IN_CORE_PCM;
        buf.channels = 6u;
        buf.pcm = bed6.data();
        buf.sample_count = DEKOPHONY_FRAME_SAMPLES * 2u;
        buf.sample_rate = 44100u;
        CHECK(dekophony_stream_push(stream, &buf, nullptr, nullptr) == DEKOPHONY_ERR_INVALID_ARGUMENT);
        buf.sample_rate = 48000u;
        CHECK(dekophony_stream_push(stream, &buf, nullptr, nullptr) == DEKOPHONY_OK);
    }
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);

    dekophony_stream_status_info st{};
    st.struct_size = sizeof(st);
    st.struct_version = DEKOPHONY_ABI_VERSION;
    CHECK(dekophony_stream_status(stream, &st) == DEKOPHONY_OK);
    CHECK(st.truncated_joc_frames == 1u);
    CHECK(st.frames_in == 2u);

    // Flush must account for both inputs. Reset must discard a partial
    // frame and restore the PCM and metadata clocks to the same origin.
    CHECK(dekophony_stream_reset(stream) == DEKOPHONY_OK);
    CHECK(push_eac3_buf(frame1) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_ERR_INPUT_FORMAT);
    CHECK(dekophony_stream_reset(stream) == DEKOPHONY_OK);
    dekophony_stream_buffer pcm{};
    pcm.struct_size = sizeof(pcm);
    pcm.struct_version = DEKOPHONY_ABI_VERSION;
    pcm.kind = DEKOPHONY_STREAM_IN_CORE_PCM;
    pcm.pcm = bed6.data();
    pcm.sample_count = 1u;
    CHECK(dekophony_stream_push(stream, &pcm, nullptr, nullptr) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_ERR_INPUT_FORMAT);

    CHECK(dekophony_stream_reset(stream) == DEKOPHONY_OK);
    CHECK(dekophony_stream_push(stream, &pcm, nullptr, nullptr) == DEKOPHONY_OK);
    CHECK(push_eac3_buf(frame1) == DEKOPHONY_OK);
    pcm.sample_count = DEKOPHONY_FRAME_SAMPLES - 1u;
    pcm.pcm += 6;
    CHECK(dekophony_stream_push(stream, &pcm, nullptr, nullptr) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);
    CHECK(dekophony_stream_status(stream, &st) == DEKOPHONY_OK);
    CHECK(st.frames_in == 1u && st.truncated_joc_frames == 0u);
    dekophony_stream_destroy(stream);
}

void test_master_task_config() {
    dekophony_task_config cfg{};
    cfg.struct_size = sizeof(cfg);
    cfg.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    cfg.flags = DEKOPHONY_TASK_F_METADATA_ONLY;
    cfg.input_path = "test_layout.ec3";
    std::ofstream(cfg.input_path) << "fixture";
    cfg.output_path = "fixture.wav";
    auto validate = [&] { return dekophony_task_validate(&cfg, nullptr, 0, nullptr); };
    cfg.operation = DEKOPHONY_OP_ADM_BWF;
    cfg.bed_layout = "0.1";
    CHECK(validate() == DEKOPHONY_ERR_INVALID_CONFIG);
    cfg.adm_binaural_mode = 5;
    cfg.trajectory_mode = 2;
    std::uint32_t count = 0;
    dekophony_validation_issue issues[3]{};
    CHECK(dekophony_task_validate(&cfg, issues, 3, &count) == DEKOPHONY_ERR_INVALID_CONFIG);
    CHECK(count == 3);
    CHECK(std::strcmp(issues[0].field, "bed_layout") == 0);
    CHECK(std::strcmp(issues[1].field, "adm_binaural_mode") == 0);
    CHECK(std::strcmp(issues[2].field, "trajectory_mode") == 0);
    cfg.adm_binaural_mode = DEKOPHONY_BINAURAL_MID;
    cfg.trajectory_mode = DEKOPHONY_TRAJECTORY_COMPACT;
    cfg.operation = DEKOPHONY_OP_DAMF;
    cfg.output_path = "fixture";
    CHECK(validate() == DEKOPHONY_OK);
    cfg.metadata_json_path = "./fixture.atmos.audio";
    CHECK(validate() == DEKOPHONY_ERR_INVALID_CONFIG);
    cfg.metadata_json_path = nullptr;
    cfg.bed_layout = "9.1.6";
    CHECK(validate() == DEKOPHONY_ERR_INVALID_CONFIG);
    cfg.operation = DEKOPHONY_OP_SPEAKER;
    cfg.speaker_layout_name = "5.1";
    cfg.bed_layout = "5.1";
    CHECK(validate() == DEKOPHONY_ERR_INVALID_CONFIG);
    cfg.operation = DEKOPHONY_OP_ADM_BWF;
    cfg.bed_layout = nullptr;
    CHECK(validate() == DEKOPHONY_OK);
    // Size alone cannot distinguish the old and current input field offsets.
    for (unsigned version : {0u, 4u, 5u, DEKOPHONY_ABI_VERSION, DEKOPHONY_TASK_CONFIG_VERSION + 1u}) {
        cfg.struct_version = version;
        CHECK(validate() == DEKOPHONY_ERR_INVALID_ARGUMENT);
        CHECK(dekophony_task_execute(&cfg, nullptr, nullptr) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    }
    cfg.struct_version = DEKOPHONY_TASK_CONFIG_VERSION;
    --cfg.struct_size;
    CHECK(validate() == DEKOPHONY_ERR_INVALID_ARGUMENT);
    CHECK(std::filesystem::remove(cfg.input_path));
}

// Reuse a single metadata + core PCM stream after draining its room tail.
std::uint64_t pcm_tail_test_samples(const char* model, std::uint32_t flags, double seconds) {
    dekophony_stream_config config{};
    config.struct_size = sizeof(config);
    config.struct_version = DEKOPHONY_ABI_VERSION;
    config.input = DEKOPHONY_STREAM_IN_PCM_LAYOUT;
    config.output = DEKOPHONY_STREAM_OUT_BINAURAL;
    config.personalized_headphone_path = model;
    config.reserved_binaural_flags = flags;
    config.binaural_tail_seconds = seconds;
    dekophony_stream* stream = nullptr;
    CHECK(dekophony_stream_create(&config, &stream) == DEKOPHONY_OK);
    if (!stream) { return 0; }
    const float pair[] = {0.25f, 0.0f};
    dekophony_stream_buffer in{};
    in.struct_size = sizeof(in);
    in.struct_version = DEKOPHONY_ABI_VERSION;
    in.kind = config.input;
    in.pcm = pair;
    in.channels = 2;
    in.sample_count = 1;
    in.sample_rate = 48000;
    CHECK(dekophony_stream_push(stream, &in, nullptr, nullptr) == DEKOPHONY_OK);
    CHECK(dekophony_stream_flush(stream) == DEKOPHONY_OK);
    dekophony_stream_status_info info{};
    info.struct_size = sizeof(info);
    CHECK(dekophony_stream_status(stream, &info) == DEKOPHONY_OK);
    CHECK(dekophony_stream_destroy(stream) == DEKOPHONY_OK);
    return info.buffered_samples;
}

void test_binaural_stream_reset(const char* model_path) {
    // Rosella rounds the requested tail and filterbank delay to whole blocks.
    const auto zero = pcm_tail_test_samples(model_path, DEKOPHONY_STREAM_F_EXPLICIT_TAIL, 0);
    const auto defaults = pcm_tail_test_samples(model_path, 0, 0);
    CHECK(zero >= DEKOPHONY_FRAME_SAMPLES && zero < DEKOPHONY_FRAME_SAMPLES + 2 * DEKOPHONY_BINAURAL_BLOCK_SAMPLES);
    CHECK(defaults > zero && defaults == pcm_tail_test_samples(model_path, 0, 5));

    dekophony::stream::Config config;
    config.input = DEKOPHONY_STREAM_IN_EAC3;
    config.output = DEKOPHONY_STREAM_OUT_BINAURAL;
    config.personalized_headphone_path = model_path;
    config.tail_seconds = 0.02;
    dekophony::stream::Stream stream;
    const auto created = stream.create(config);
    CHECK(created.ok());
    if (!created.ok()) { return; }

    Id14Spec spec;
    spec.dmx_config_idx = 3;
    spec.present = true;
    const auto frame = wrap_eac3_51(make_joc_emdf_container(
        from_hex("0304680004545313880D45301000"), make_id14_payload(spec)));
    std::vector<float> core(DEKOPHONY_FRAME_SAMPLES * 6, 0.0f);
    core[3] = 0.25f;
    const auto render = [&]() {
        CHECK(stream.push_eac3(frame.data(), frame.size(), nullptr).ok());
        CHECK(stream.push_core_pcm(core.data(), DEKOPHONY_FRAME_SAMPLES, 6, nullptr).ok());
        CHECK(stream.flush().ok());
        CHECK(stream.info().frames_in == 1u);
        const auto samples = stream.buffered_samples();
        std::vector<float> stereo(2 * samples);
        std::size_t produced = 0;
        CHECK(stream.pull(stereo.data(), samples, &produced).ok());
        CHECK(produced == samples);
        return stereo;
    };
    const auto first = render();
    CHECK(std::any_of(first.begin(), first.end(), [](float x) { return x != 0.0f; }));
    CHECK(stream.reset().ok());
    CHECK(stream.info().samples_in == 0u && !stream.info().ended);
    CHECK(render() == first);
}

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--pipe-cli") == 0) {
        const auto args = dekophony::cli::command_line_arguments(argc, argv);
        test_pipe_cli(args[2], args[3]);
        return g_failures == 0 ? 0 : 1;
    }
    if ((argc == 3 || argc == 4) && std::strcmp(argv[1], "--wav-cli") == 0) {
        const auto args = dekophony::cli::command_line_arguments(argc, argv);
        test_wav_cli(args[2], argc == 4 ? args[3] : "");
        return g_failures == 0 ? 0 : 1;
    }
    if (argc == 3 && std::strcmp(argv[1], "--binaural-reset") == 0) {
        test_binaural_stream_reset(argv[2]);
        return g_failures == 0 ? 0 : 1;
    }
    test_sha256();
    test_crc32_and_inflate();
    test_bit_reader();
    test_build_identifiers();
    test_eac3_frame_bytes();
    test_mini_json();
    test_json_text();
    test_task_result_json();
    test_master_task_config();
    test_npy();
    test_oamd_and_adm_helpers();
    test_dbmd_auto_trim();
    test_oamd_trim_parse();
    test_speaker_trim_parameters();
    test_speaker_warp_and_trim();
    test_speaker_surround_fold();
    test_speaker_frame_trim_events();
    test_dbmd_and_axml_trim();
    test_adm_object_metadata();
    test_pcm_resampler();
    test_wav_input();
    test_int24_packing();
    test_utf8_paths();
    test_process_runner();
    test_public_filterbank_tables();
    test_npy_and_zip_writers();
    test_rosella_model_errors();
    test_rosella_filterbank_config();
    test_stream_render_ahead();
    test_pcm_layout_stream();
    test_stream_status_struct_sizes();
    test_clipgain_first_frame_uses_its_own_gain();
    test_clipgain_change_applies_to_the_current_frame();
    test_clipgain_reset_clears_the_previous_gain();
    test_joc_clipgain_formula();
    test_joc_parse_status_and_offset_ts();
    test_joc_truncated_payload_status();
    test_joc_container_selection();
    test_fragmented_joc();
    test_eac3_frame_truncated_joc_payload();
    test_joc_reconstruction_threads();
    test_joc_lfe_clipgain_ramp();
    test_joc_passthrough_8_plane_layout();
    test_joc_no_metadata_midstream_holds();
    test_joc_frame_state_machine();
    test_joc_truncated_frame_holds_previous_matrix();
    test_joc_no_previous_interpolation();
    test_binaural_timeline_full_frame_state();
    test_joc_layout_change_on_hold_frame();
    test_metadata_frame_count();
    test_injected_pcm_decoder();
    test_stream_truncated_leading_frame_defers_bed_plan();
    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
