#include "dekophony/multichannel_pcm.h"

#include <cstdio>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (false)

int main() {
    using namespace dekophony::multichannel;
    using dekophony::audio::ObjectAudioFrame;
    PcmSource source;
    ObjectAudioFrame frame;
    constexpr auto n = dekophony::audio::kFrameSamples;
    for (const auto channels : {2u, 6u, 8u}) {
        Options options;
        options.channels = channels;
        CHECK(source.open(options).ok());
        const bool lfe = channels > 2;
        const unsigned objects = channels - (lfe ? 1u : 0u);
        std::vector<float> pcm((n + 1) * channels);
        for (std::size_t i = 0; i < pcm.size(); ++i) { pcm[i] = static_cast<float>(i); }
        CHECK(source.push({pcm.data(), channels}).ok());
        CHECK(!source.ready());
        CHECK(source.push({pcm.data() + channels, pcm.size() - channels}).ok());
        CHECK(source.ready() && source.pull(frame).ok());
        CHECK(frame.valid() && frame.frame_samples == n && frame.pts_samples == 0);
        CHECK(frame.metadata && frame.object_count == objects && frame.object_delay_samples == 0);
        const auto& scene = *frame.metadata;
        const auto indices = dekophony::audio::object_indices(scene);
        CHECK(indices.size() == objects && scene.program.lfe_present == lfe);
        CHECK(scene.object_count == channels && scene.block_count == 1);
        CHECK(frame.plane(0)[1] == (lfe ? pcm[channels + 3] : 0.0f));
        for (unsigned i = 0; i < objects; ++i) {
            const auto& r = scene.objects[indices[i]].blocks[0].render;
            CHECK(r.qz == 0 && r.gain_q == 4096);
            CHECK(r.qy == (i < 3 ? 0 : i < 5 ? 32767 : 16384));
            CHECK(frame.plane(i + 1)[1] == pcm[channels + i + (i >= 3 ? 1 : 0)]);
        }
        CHECK(!source.ready() && source.finish().ok() && source.ready());
        CHECK(source.pull(frame).ok() && !source.ready() && !source.push(pcm).ok());
        CHECK(frame.valid() && frame.frame_samples == 1 && frame.pts_samples == n);
        CHECK(!frame.metadata && frame.plane(objects)[0] == pcm.back());
    }

    Options options;
    options.layout = "2.0";
    options.positions = {{-0.5, 0, -0.5}, {0.5, 0, 1}};
    options.gain_db = -6.020599913279624;
    CHECK(source.open(options).ok());
    const float stereo[] = {0.25f, -0.5f};
    CHECK(!source.push({stereo, 1}).ok());
    for (int pass = 0; pass < 2; ++pass) {
        CHECK(source.push(stereo).ok() && source.finish().ok() && source.pull(frame).ok());
        CHECK(frame.metadata && frame.pts_samples == 0 && frame.plane(1)[0] == 0.125f);
        const auto& r = frame.metadata->objects[0].blocks[0].render;
        CHECK(r.qx == 8192 && r.qy == 16384 && r.qz == -16384);
        source.reset();
    }
    options.channels = 6;
    CHECK(!source.open(options).ok());
    options.channels = 2;
    options.positions[0].z = 1.1;
    CHECK(!source.open(options).ok());
    return 0;
}
