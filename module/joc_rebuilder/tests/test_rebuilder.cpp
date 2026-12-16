#include "dekophony/rebuilder.h"
#include "dekophony/metadata_inspection.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

// Synthetic 5.1 syncframe with the two-block ID11 used by test_core and a
// one-object ID14 (config=3, seq=1, coarse dense MTX deltas 1,0,0,0,0).
// No encoded audio is decoded here. The PCM below is entirely independent.
constexpr std::uint8_t frame[] = {
    0x0b, 0x77, 0x00, 0x13, 0x3f, 0x80, 0x00, 0x00, 0x58, 0x38,
    0x00, 0x1c, 0x02, 0xc8, 0x20, 0x00, 0xc0, 0x08, 0x23, 0x00,
    0x40, 0x02, 0x28, 0x09, 0x94, 0x18, 0xeb, 0x50, 0x03, 0x88,
    0x20, 0x00, 0x63, 0x00, 0x40, 0x00, 0x30, 0x18, 0x00, 0x00
};
constexpr std::uint8_t no_metadata[] = {0x0b, 0x77, 0, 3, 0x3f, 0x80, 0, 0};

int main() {
    using namespace dekophony::audio;
    // File diagnostics keep the single-block view. Reconstruction accepts both blocks.
    std::optional<dekophony::rebuild::MetadataSummary> summary{std::in_place};
    CHECK(dekophony::rebuild::inspect_metadata(no_metadata, 0, summary).ok() && !summary);
    CHECK(!dekophony::rebuild::inspect_metadata(frame, 1, summary).ok() && !summary);
    CHECK(!dekophony::rebuild::probe_trim(no_metadata));

    dekophony::rebuild::Rebuilder builder;
    CHECK(!builder.push_metadata(frame).ok());
    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(no_metadata).ok());
    for (const auto byte : frame) {
        CHECK(builder.push_metadata({&byte, 1}).ok());
    }
    CHECK(!builder.ready());
    CHECK(builder.finish_metadata().ok());
    CHECK(builder.ready() && builder.layout() == CoreLayout::Surround51);
    CHECK(!builder.push_metadata(frame).ok());

    CorePcmFrame pcm;
    ObjectAudioFrame result;
    pcm.layout = builder.layout();
    pcm.interleaved.resize(6 * kFrameSamples);
    for (unsigned i = 0; i < 6; ++i) { pcm.interleaved[i] = (i + 1) / 16.0f; }
    pcm.sample_rate = 44100;
    CHECK(!builder.rebuild(pcm, result).ok());
    pcm.sample_rate = kSampleRate;
    pcm.layout = CoreLayout::Rear71;
    CHECK(!builder.rebuild(pcm, result).ok());
    pcm.layout = builder.layout();
    pcm.pts_samples = kFrameSamples;
    CHECK(!builder.rebuild(pcm, result).ok());
    pcm.pts_samples = 0;
    pcm.interleaved.pop_back();
    CHECK(!builder.rebuild(pcm, result).ok());
    pcm.interleaved.push_back(0);
    CHECK(builder.rebuild(pcm, result).ok());
    CHECK(result.valid() && result.pts_samples == 0 && !result.metadata);
    CHECK(result.object_count == 15 && result.plane(16) == nullptr);
    constexpr unsigned order[] = {3, 0, 1, 2, 4, 5};
    for (unsigned i = 0; i < 6; ++i) {
        CHECK(result.plane(i)[1217] == pcm.interleaved[order[i]]);
    }
    CHECK(builder.stats().missing_joc_frames == 1);

    pcm.pts_samples = kFrameSamples;
    CHECK(builder.rebuild(pcm, result).ok());
    CHECK(!builder.ready() && result.valid() && result.metadata);
    CHECK(result.object_delay_samples == 1473 && result.pts_samples == kFrameSamples);
    const auto& scene = *result.metadata;
    CHECK(scene.block_count == 2 && scene.object_count == 1);
    CHECK(object_indices(scene) == std::vector<std::uint32_t>{0});
    const auto& render = scene.objects.front().blocks.front().render;
    CHECK(render.qx == 6342 && render.qy == 21141);
    CHECK(std::any_of(result.plane(1), result.plane(2), [](float x) { return x != 0; }));
    CHECK(!builder.rebuild(pcm, result).ok());
    CHECK(builder.stats().frames == 2 && builder.stats().oamd_payloads == 1);

    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(std::span(frame).first(20)).ok());
    CHECK(!builder.finish_metadata().ok());
    CHECK(!builder.ready());
    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(no_metadata).ok());
    CHECK(!builder.finish_metadata().ok());
    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(frame).ok());
    CHECK(builder.finish_metadata().ok());
    pcm.pts_samples = 0;
    CHECK(builder.rebuild(pcm, result).ok());
    CHECK(result.valid() && result.metadata && result.pts_samples == 0);
    CHECK(builder.stats().frames == 1);

    // All 64 phases of a unit-impulse test can share one slot. The other
    // response lobes lie at multiples of 128 samples from the main peak.
    // Exercise both the ordinary and the wraparound lane of the math note.
    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(frame).ok());
    CHECK(builder.finish_metadata().ok());
    std::fill(pcm.interleaved.begin(), pcm.interleaved.end(), 0.0f);
    for (unsigned n = 0; n < 64; ++n) { pcm.interleaved[n * 6] = 1; }
    CHECK(builder.rebuild(pcm, result).ok());
    const double coefficient = 820.0 / 4096;
    for (unsigned n = 0; n < kFrameSamples; ++n) {
        const double value = result.plane(1)[n] / coefficient;
        if (n >= 1217 && n < 1217 + 64) {
            CHECK(std::abs(value - 1.0) < 4e-7);
        } else {
            CHECK(std::abs(value) < 2.23e-4);
        }
    }
    // Missing metadata after a valid frame means hold the matrix on new
    // audio. Passthrough would give 1 at sample 1217, silence would give 0.
    CHECK(builder.open().ok());
    CHECK(builder.push_metadata(frame).ok());
    CHECK(builder.push_metadata(no_metadata).ok());
    CHECK(builder.finish_metadata().ok());
    std::fill(pcm.interleaved.begin(), pcm.interleaved.end(), 0.0f);
    CHECK(builder.rebuild(pcm, result).ok() && result.metadata);
    pcm.pts_samples = kFrameSamples;
    pcm.interleaved[0] = 1;
    pcm.interleaved[3] = 0.25f;
    CHECK(builder.rebuild(pcm, result).ok() && !result.metadata);
    CHECK(std::abs(result.plane(1)[1217] - coefficient) < 1e-7);
    CHECK(result.plane(0)[1217] == 0.25f);

    // Even a one-frame prefix may need a later valid group to choose
    // the layout. Only the requested prefix should become readable.
    dekophony::rebuild::Options prefix;
    prefix.frame_limit = 1;
    CHECK(builder.open(prefix).ok());
    CHECK(builder.push_metadata(no_metadata).ok());
    CHECK(builder.push_metadata(frame).ok());
    CHECK(builder.finish_metadata().ok());
    pcm.pts_samples = 0;
    CHECK(builder.rebuild(pcm, result).ok() && !result.metadata);
    CHECK(!builder.ready() && builder.stats().frames == 1);
    CHECK(result.plane(1)[1217] == 1.0f);

    // Change only the surround phase flag between two valid 5.1 frames.
    // ID14 starts at bit 261. Give Ls the single nonzero MTX coefficient
    // (Huffman 0,0,0,11,0). The second frame advances the sequence to 2.
    auto first = std::to_array(frame);
    first[37] = 0x03;
    auto second = first;
    second[36] = 0x50;  // keep the object-present bit set
    auto switched = second;
    switched[32] = 0x60;  // config 3 -> 0
    std::vector<float> reference;
    for (int trial = 0; trial < 3; ++trial) {
        dekophony::rebuild::Options options;
        options.lock_initial_phase = trial == 1;
        CHECK(builder.open(options).ok());
        CHECK(builder.push_metadata(first).ok());
        CHECK(builder.push_metadata(trial == 0 ? second : switched).ok());
        CHECK(builder.finish_metadata().ok());
        std::fill(pcm.interleaved.begin(), pcm.interleaved.end(), 0.0f);
        pcm.pts_samples = 0;
        CHECK(builder.rebuild(pcm, result).ok());
        pcm.pts_samples = kFrameSamples;
        pcm.interleaved[4] = 1;
        CHECK(builder.rebuild(pcm, result).ok());
        if (trial == 0) { reference = result.pcm_planar; }
        if (trial == 1) { CHECK(result.pcm_planar == reference); }
        if (trial == 2) {
            CHECK(result.pcm_planar != reference);
            CHECK(std::abs(result.plane(1)[1217] - coefficient) < 1e-7);
        }
    }
    return 0;
}
