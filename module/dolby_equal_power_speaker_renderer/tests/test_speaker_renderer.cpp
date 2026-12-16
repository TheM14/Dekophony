#include "dekophony/dolby_equal_power_speaker.h"

#include <cmath>
#include <cstdio>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (false)

namespace {

dekophony::audio::ObjectAudioFrame left(std::uint32_t samples, std::uint32_t objects = 1) {
    dekophony::audio::ObjectAudioFrame frame;
    frame.frame_samples = samples;
    frame.object_count = objects;
    frame.pcm_planar.assign((objects + 1u) * samples, 0.0f);
    for (std::size_t i = 0; i < samples; ++i) { frame.pcm_planar[objects * samples + i] = 1; }
    auto& scene = frame.metadata.emplace();
    scene.object_count = objects;
    scene.block_count = 1;
    scene.blocks.emplace_back();
    scene.objects.resize(objects);
    for (auto& object : scene.objects) { object.blocks.emplace_back().render.qx = 0; }
    return frame;
}

}  // namespace

int main() {
    dekophony::dolby_equal_power::Renderer implementation;
    dekophony::speaker::Renderer& renderer = implementation;
    dekophony::speaker::Options options;
    std::vector<double> out;
    CHECK(!renderer.render(left(1), out).ok());
    CHECK(!renderer.open(options).ok());
    CHECK(dekophony::dolby_equal_power::layouts().size() == 12);
    for (const auto& layout : dekophony::dolby_equal_power::layouts()) {
        options.layout = layout.name;
        CHECK(renderer.open(options).ok());
        CHECK(renderer.layout() == &layout && renderer.output_channels() == layout.channels.size());
        CHECK(renderer.render(left(37), out).ok());
        CHECK(out.size() == 37 * layout.channels.size());
        CHECK(out[0] > 0 && std::isfinite(out[0]));
    }

    options.layout = "2.0";
    options.initial_trim.emplace().global_trim_mode = 1;
    CHECK(renderer.open(options).ok());
    auto frame = left(96, 19);  // only the last plane carries sound
    frame.metadata->blocks[0].ramp_duration_samples = 64;
    CHECK(renderer.render(frame, out).ok());
    for (int i = 0; i < 96; ++i) {
        CHECK(out[2 * i] == (i < 64 ? i / 64.0 : 1.0));
        CHECK(out[2 * i + 1] == 0.0);
    }
    const auto reference = out;
    CHECK(!renderer.render(frame, out).ok());  // discontinuous PTS
    CHECK(renderer.reset().ok());
    std::vector<double> split;
    std::uint64_t pts = 0;
    for (unsigned n : {13u, 29u, 54u}) {
        auto part = left(n, 19);
        part.pts_samples = pts;
        if (pts == 0) { part.metadata = frame.metadata; }
        else { part.metadata.reset(); }
        CHECK(renderer.render(part, out).ok());
        split.insert(split.end(), out.begin(), out.end());
        pts += n;
    }
    CHECK(reference == split);

    CHECK(renderer.reset().ok());
    frame = left(96);
    frame.object_delay_samples = 16;  // tie rounds to the earlier block
    auto& scene = *frame.metadata;
    scene.block_count = 2;
    scene.blocks.push_back({32, 0});
    scene.objects[0].blocks.emplace_back().render.not_active = true;
    CHECK(renderer.render(frame, out).ok());
    CHECK(out[0] == 1 && out[62] == 1 && out[64] == 0);
    options.metadata_offset = 0;
    CHECK(renderer.open(options).ok());
    frame.object_delay_samples = 64;
    CHECK(renderer.render(frame, out).ok() && out[0] == 1);

    // The legacy schedule includes both sample_offset and block_offset_samples.
    frame = left(96);
    frame.metadata->sample_offset = 32;
    frame.metadata->blocks[0].block_offset_samples = 32;
    frame.outer_offset = 64;
    CHECK(renderer.reset().ok());
    CHECK(renderer.render(frame, out).ok());
    CHECK(out[126] == 0 && out[128] == 1);
    frame.pts_samples = 96;
    frame.metadata->blocks[0].block_offset_samples = 160;
    frame.metadata->objects[0].blocks[0].render.not_active = true;
    CHECK(renderer.render(frame, out).ok() && out[190] == 1);
    frame.pts_samples += frame.frame_samples;
    frame.metadata.reset();
    CHECK(renderer.render(frame, out).ok() && out[0] == 0);  // applied at frame end

    options.layout = "5.1";
    CHECK(renderer.open(options).ok());
    frame = left(32);
    frame.pcm_planar[0] = 0.25f;
    auto& s = *frame.metadata;
    s.program.num_bed_objects = 1;
    s.program.bed_labels = {dekophony::audio::BedChannel::kLfe};
    s.objects[0].kind = dekophony::audio::ObjectKind::kBed;
    CHECK(renderer.render(frame, out).ok());
    CHECK(out[3] == 0.25 && out[0] == 0);
    CHECK(renderer.reset().ok());
    frame.pcm_planar.pop_back();
    CHECK(!renderer.render(frame, out).ok());
    frame = left(32);
    frame.metadata->objects[0].blocks[0].render.qx = -1;
    CHECK(!renderer.render(frame, out).ok());

    // The descriptors must identify the actual PCM channel after permutation.
    for (auto name : {"7.1", "9.1.6"}) {
        options.layout = name;
        const bool wide = options.layout == "9.1.6";
        CHECK(renderer.open(options).ok());
        frame = left(32);
        frame.metadata->objects[0].blocks[0].render.qy = wide ? 5285 : 16384;
        CHECK(renderer.render(frame, out).ok());
        const auto index = wide ? 14u : 6u;
        CHECK(out[index] == 1.0);
        CHECK(std::string_view(renderer.layout()->channels[index]) == (wide ? "Lw" : "Ls"));
    }

    // A 5.1 output uses a different ISF basis when warp switches to 7.1 folding.
    options.layout = "5.1";
    CHECK(renderer.open(options).ok());
    frame = left(32, 4);
    auto& isf = *frame.metadata;
    isf.program.isf_idx = 0;
    isf.program.num_isf_objects = 4;
    for (auto& object : isf.objects) { object.kind = dekophony::audio::ObjectKind::kIsf; }
    CHECK(renderer.render(frame, out).ok());
    const auto direct = out;
    frame.pts_samples = 32;
    isf.has_trim = true;
    isf.trim.global_trim_mode = 1;
    isf.trim.warp_mode = 2;
    CHECK(renderer.render(frame, out).ok());
    const auto folded = out;
    CHECK(renderer.reset().ok());
    frame.pts_samples = 0;
    CHECK(renderer.render(frame, out).ok());
    CHECK(out == folded && out != direct);
    return 0;
}
