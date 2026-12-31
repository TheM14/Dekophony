#include <cstdio>

#include "dekophony/object_audio_abi.h"

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (false)

int main() {
    using namespace dekophony::audio;
    ObjectAudioFrame frame;
    frame.pts_samples = UINT64_C(1) << 34;
    frame.outer_offset = -17;
    frame.object_delay_samples = 1473;
    frame.frame_samples = 37;
    frame.object_count = 19;
    frame.pcm_planar.resize(20 * 37);
    auto& scene = frame.metadata.emplace();
    scene.object_count = 3;
    scene.block_count = 2;
    scene.sample_offset = 3;
    scene.blocks = {{3, 0}, {35, 32}};
    scene.objects.resize(3);
    for (auto& object : scene.objects) { object.blocks.resize(2); }
    scene.objects[0].kind = ObjectKind::kBed;
    scene.objects[1].kind = ObjectKind::kIsf;
    scene.program.num_bed_objects = 1;
    scene.program.bed_labels = {BedChannel::kLfe2};
    scene.program.num_isf_objects = 1;
    scene.program.isf_idx = 4;
    scene.program.content_dynamic = true;
    scene.program.num_dynamic_objects = 1;
    auto& state = scene.objects[2].blocks[1].render;
    state.qz = -1337;
    state.gain_q = 0;
    state.enable_elevation = false;
    state.size_q[2] = 415;
    state.snap = true;
    state.binaural_mode = BinauralMode::Off;
    scene.objects[2].blocks[0].render.binaural_mode = BinauralMode::Far;
    scene.has_trim = true;
    scene.trim.configs[8].kind = TrimConfigKind::kExplicit;
    scene.trim.configs[8].height = -1.125;
    scene.trim.disable_per_object[15] = true;
    scene.size_mismatch.push_back({1, 2, 3, 4, 5});

    abi::FrameWriter writer;
    abi::FrameReader reader;
    dekophony_object_frame wire{};
    ObjectAudioFrameView view;
    CHECK(writer.write(frame.view(), wire) == DEKOPHONY_OK);
    CHECK(wire.abi_version == DEKOPHONY_OBJECT_AUDIO_ABI_VERSION);
    CHECK(wire.metadata->states[5].has_binaural_mode && wire.metadata->states[5].binaural_mode == 0);
    CHECK(wire.metadata->states[4].binaural_mode == DEKOPHONY_OBJECT_BINAURAL_FAR);
    CHECK(!wire.metadata->states[0].has_binaural_mode);
    CHECK(wire.pcm_planar == frame.pcm_planar.data() && wire.pcm_count == 740);
    CHECK(wire.metadata->state_count == 6 && wire.metadata->states[5].qz == -1337);
    CHECK(reader.read(&wire, view) == DEKOPHONY_OK && view.valid());
    CHECK(view.plane(19) == frame.plane(19) && !view.plane(20));
    CHECK(view.pts_samples == frame.pts_samples && view.outer_offset == -17);
    CHECK(view.object_delay_samples == 1473 && view.metadata->sample_offset == 3);
    CHECK(view.metadata->blocks[1].block_offset_samples == 35);
    CHECK(view.metadata->program.isf_idx == 4 && view.metadata->program.content_dynamic);
    CHECK(is_lfe_bed_object(*view.metadata, 0) && view.metadata->objects[1].kind == ObjectKind::kIsf);
    const auto& out = view.metadata->objects[2].blocks[1].render;
    CHECK(out.binaural_mode == BinauralMode::Off);
    CHECK(view.metadata->objects[2].blocks[0].render.binaural_mode == BinauralMode::Far);
    CHECK(out.qz == -1337 && out.gain_q == 0 && !out.enable_elevation && out.snap && out.size_q[2] == 415);
    CHECK(view.metadata->has_trim && view.metadata->trim.configs[8].height == -1.125);
    CHECK(view.metadata->trim.disable_per_object[15] && view.metadata->size_mismatch[0].parsed_end_bit == 5);

    auto bad = wire;
    ++bad.abi_version;
    CHECK(reader.read(&bad, view) == DEKOPHONY_ERR_NOT_SUPPORTED && !view.valid());
    bad = wire;
    --bad.pcm_count;
    CHECK(reader.read(&bad, view) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    auto modified = *wire.metadata;
    bad = wire;
    bad.metadata = &modified;
    --modified.state_count;
    CHECK(reader.read(&bad, view) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    ++modified.state_count;
    modified.program = nullptr;
    modified.trim = nullptr;
    CHECK(reader.read(&bad, view) == DEKOPHONY_OK);
    CHECK(view.metadata->program.isf_idx == -1 && !view.metadata->has_trim);
    // The old record's padding has no meaning, even when a reader reuses its scene.
    std::vector<dekophony_object_state> states(modified.states, modified.states + modified.state_count);
    modified.states = states.data();
    states[5].binaural_mode = 255;
    CHECK(reader.read(&bad, view) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    states[5].has_binaural_mode = 255;
    bad.abi_version = DEKOPHONY_OBJECT_AUDIO_ABI_V1;
    CHECK(reader.read(&bad, view) == DEKOPHONY_OK);
    CHECK(!view.metadata->objects[2].blocks[1].render.binaural_mode);
    state.binaural_mode = static_cast<BinauralMode>(4);
    CHECK(writer.write(frame.view(), wire) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    state.binaural_mode.reset();
    scene.objects[2].blocks[0].render.binaural_mode.reset();
    CHECK(writer.write(frame.view(), wire) == DEKOPHONY_OK);
    CHECK(wire.abi_version == DEKOPHONY_OBJECT_AUDIO_ABI_V1);
    CHECK(reader.read(&wire, view) == DEKOPHONY_OK && !view.metadata->objects[2].blocks[0].render.binaural_mode);
    frame.metadata.reset();
    CHECK(writer.write(frame.view(), wire) == DEKOPHONY_OK);
    CHECK(reader.read(&wire, view) == DEKOPHONY_OK && !view.metadata);
    return 0;
}
