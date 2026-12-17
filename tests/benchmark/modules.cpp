#include "runner.h"

#include <numbers>
#include <string_view>

#include "dekophony_eac3.h"
#include "dekophony_joc.h"
#include "dekophony_multichannel_pcm.h"
#include "../support/synthetic_joc.h"

namespace bench {
namespace {

// Six interleaved channels, with a periodic FL tone and a separate LFE impulse.
using Block = std::array<float, 6 * frame_samples>;
Block carrier() {
    Block block{};
    for (unsigned i = 0; i < frame_samples; ++i) {
        block[6 * i] = static_cast<float>(0.2 * std::sin(2 * std::numbers::pi * i / 96));
    }
    block[6 * 17 + 3] = 0.125f;
    return block;
}

void multichannel(const char* path) {
    identify(dekophony_multichannel_pcm_abi_version, DEKOPHONY_MULTICHANNEL_PCM_ABI_VERSION, path);
    const auto block = carrier();
    constexpr unsigned tail = 37;
    measure("PCM 5.1 to objects", samples + tail, [&](bool verify) {
        dekophony_pcm_source* source = nullptr;
        CHECK(dekophony_multichannel_pcm_create("5.1", 6, 0, nullptr, 0, &source) == DEKOPHONY_OK);
        auto owner = own(source, dekophony_multichannel_pcm_destroy);
        for (unsigned i = 0; i <= frames; ++i) {
            const unsigned n = i < frames ? frame_samples : tail;
            CHECK(dekophony_multichannel_pcm_push(source, block.data(), n) == DEKOPHONY_OK);
            if (i == frames) {
                CHECK(!dekophony_multichannel_pcm_ready(source));
                CHECK(dekophony_multichannel_pcm_finish(source) == DEKOPHONY_OK);
            }
            dekophony_object_frame frame{};
            CHECK(dekophony_multichannel_pcm_pull(source, &frame) == DEKOPHONY_OK);
            if (!verify) { continue; }
            CHECK(dekophony_object_frame_validate(&frame) == DEKOPHONY_OK);
            CHECK(frame.pts_samples == i * frame_samples && frame.frame_samples == n);
            CHECK(frame.object_count == 5 && (i != 0 || frame.metadata));
            CHECK(std::abs(frame.pcm_planar[17] - 0.125) < 1e-6);
            CHECK(power(frame.pcm_planar + n, n) > 0.005);
            CHECK(power(frame.pcm_planar + 2 * n, 4 * n) < 1e-10);
        }
        CHECK(!dekophony_multichannel_pcm_ready(source));
    });
}

void joc(const char* path) {
    identify(dekophony_joc_abi_version, DEKOPHONY_JOC_ABI_VERSION, path);
    const auto block = carrier();
    std::array<std::array<uint8_t, sizeof(synthetic_joc_frame)>, frames> metadata{};
    for (unsigned i = 0; i < frames; ++i) {
        metadata[i] = std::to_array(synthetic_joc_frame);
        synthetic_joc_set_sequence(metadata[i].data(), i + 1);
    }
    measure("JOC 5.1, one active object, one thread", samples, [&](bool verify) {
        dekophony_joc_rebuilder* session = nullptr;
        CHECK(dekophony_joc_create(0, 1, 1473, 0, 0, &session) == DEKOPHONY_OK);
        auto owner = own(session, dekophony_joc_destroy);
        dekophony_joc_output* output = nullptr;
        CHECK(dekophony_joc_output_create(&output) == DEKOPHONY_OK);
        auto buffer = own(output, dekophony_joc_output_destroy);
        for (const auto& bytes : metadata) {
            CHECK(dekophony_joc_push_metadata(session, bytes.data(), bytes.size()) == DEKOPHONY_OK);
        }
        CHECK(dekophony_joc_finish_metadata(session) == DEKOPHONY_OK);
        CHECK(dekophony_joc_layout(session) == DEKOPHONY_CORE_PCM_51);
        for (unsigned i = 0; i < frames; ++i) {
            const dekophony_core_pcm_frame pcm{sizeof(pcm), DEKOPHONY_CORE_PCM_ABI_VERSION,
                DEKOPHONY_CORE_PCM_51, 48000, i * frame_samples, frame_samples, 6 * frame_samples, block.data()};
            CHECK(dekophony_joc_rebuild(session, &pcm, output) == DEKOPHONY_OK);
            if (!verify) { continue; }
            const auto* frame = dekophony_joc_output_frame(output);
            CHECK(dekophony_object_frame_validate(frame) == DEKOPHONY_OK);
            CHECK(frame->pts_samples == pcm.pts_samples && frame->frame_samples == frame_samples);
            CHECK(frame->object_count == 15 && frame->metadata && frame->metadata->block_count == 2);
            CHECK(std::abs(frame->pcm_planar[17 + DEKOPHONY_LFE_DELAY_SAMPLES] - 0.125) < 1e-6);
            CHECK(power(frame->pcm_planar + frame_samples, frame_samples) > 1e-8);
            CHECK(power(frame->pcm_planar, frame->pcm_count) < 1.0);
        }
        CHECK(!dekophony_joc_ready(session));
    });
}

// Reuse the decoder_fixture CTest signal. Encoding is outside the measurement.
void ffmpeg(const char* path) {
    identify(dekophony_eac3_abi_version, DEKOPHONY_EAC3_ABI_VERSION, path);
    constexpr unsigned count = 4;
    measure("FFmpeg E-AC-3 5.1 including process start and temporary I/O", count * frame_samples,
            [](bool verify) {
        dekophony_eac3_decoder* decoder = nullptr;
        CHECK(dekophony_eac3_create_ffmpeg(nullptr, nullptr, &decoder) == DEKOPHONY_OK);
        auto owner = own(decoder, dekophony_eac3_destroy);
        CHECK(dekophony_eac3_open(decoder, "decoder_fixture.eac3", DEKOPHONY_CORE_PCM_51,
                                  count, 0, 0, 0) == DEKOPHONY_OK);
        dekophony_core_pcm_frame frame{};
        uint32_t eof = 0;
        for (unsigned i = 0; i < count; ++i) {
            CHECK(dekophony_eac3_read(decoder, &frame, &eof) == DEKOPHONY_OK && !eof);
            if (!verify) { continue; }
            CHECK(frame.struct_size == sizeof(frame) && frame.abi_version == DEKOPHONY_CORE_PCM_ABI_VERSION);
            CHECK(frame.layout == DEKOPHONY_CORE_PCM_51 && frame.sample_rate == 48000);
            CHECK(frame.frame_samples == frame_samples && frame.pts_samples == i * frame_samples);
            CHECK(frame.value_count == 6 * frame_samples && frame.interleaved);
            const double left = power(frame.interleaved, frame_samples, 6);
            CHECK(left > 0.001 && left < 0.1);
            for (unsigned c = 1; c < 6; ++c) {
                CHECK(power(frame.interleaved + c, frame_samples, 6) < left * 1e-5);
            }
        }
        CHECK(dekophony_eac3_read(decoder, &frame, &eof) == DEKOPHONY_OK && eof);
        dekophony_eac3_close(decoder);
    });
}

}  // namespace
}  // namespace bench

int main(int argc, char** argv) try {
    CHECK(argc == 3);
    const std::string_view name = argv[1];
    if (name == "pcm") { bench::multichannel(argv[2]); }
    else if (name == "joc") { bench::joc(argv[2]); }
    else if (name == "ffmpeg") { bench::ffmpeg(argv[2]); }
    else { throw std::runtime_error("unknown benchmark"); }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
