#include "dekophony/rosella_binaural.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace {

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; \
} } while (false)

dekophony::audio::ObjectAudioFrame impulse(unsigned pts, unsigned count, unsigned objects) {
    dekophony::audio::ObjectAudioFrame frame;
    frame.pts_samples = pts;
    frame.frame_samples = count;
    frame.object_count = objects;
    frame.pcm_planar.resize((objects + 1u) * count);
    if (pts == 0) {
        // Only the last plane sounds. A fixed 15-object renderer would lose it.
        frame.pcm_planar[objects * count] = 0.25f;
        auto& scene = frame.metadata.emplace();
        scene.block_count = 1;
        scene.blocks.resize(1);
        scene.object_count = objects;
        scene.objects.resize(objects);
        for (auto& object : scene.objects) { object.blocks.resize(1); }
    }
    return frame;
}

int render(const char* path, dekophony::rosella::Filterbank bank, unsigned delay) {
    dekophony::rosella::Options options;
    options.model_path = path;
    options.filterbank = bank;
    options.tail_seconds = 0.02;
    std::unique_ptr<dekophony::binaural::Renderer> renderer;
    const auto status = dekophony::rosella::create(options, renderer);
    if (!status.ok()) { std::fprintf(stderr, "%s\n", status.message().c_str()); }
    CHECK(status.ok() && renderer);
    CHECK(renderer->stats().latency_samples == delay);

    std::vector<double> stereo{1.0};
    auto frame = impulse(0, 1601, 19);
    frame.sample_rate = 44100;
    CHECK(!renderer->render(frame, stereo).ok());
    frame.sample_rate = 48000;
    CHECK(renderer->render(frame, stereo).ok() && stereo.empty());
    CHECK(!renderer->render(frame, stereo).ok());
    CHECK(!renderer->render(impulse(1601, 1, 1), stereo).ok());
    CHECK(renderer->stats().input_samples == 1601 && renderer->stats().metadata_updates == 1);
    CHECK(renderer->finish(stereo).ok());
    const auto flush = ((960u + delay + 512u + 511u) / 512u) * 512u;
    CHECK(stereo.size() == 2u * (1601u + flush - delay));
    CHECK(std::all_of(stereo.begin(), stereo.end(), [](double x) { return std::isfinite(x); }));
    CHECK(std::any_of(stereo.begin(), stereo.end(), [](double x) { return x != 0; }));
    const auto reference = stereo;
    CHECK(renderer->finish(stereo).ok() && stereo.empty());
    CHECK(!renderer->render(frame, stereo).ok());

    CHECK(renderer->reset().ok());
    CHECK(renderer->stats().input_samples == 0 && renderer->stats().metadata_updates == 0);
    CHECK(renderer->render(impulse(0, 111, 19), stereo).ok() && stereo.empty());
    CHECK(renderer->render(impulse(111, 1490, 19), stereo).ok() && stereo.empty());
    CHECK(renderer->finish(stereo).ok() && stereo == reference);

    CHECK(renderer->reset().ok());
    CHECK(renderer->render(impulse(0, 1, 0), stereo).ok());
    CHECK(renderer->finish(stereo).ok() && stereo.size() == 2u * (1u + flush - delay));
    CHECK(std::any_of(stereo.begin(), stereo.end(), [](double x) { return x != 0; }));
    CHECK(renderer->reset().ok() && renderer->finish(stereo).ok() && stereo.empty());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2) {
        CHECK(render(argv[1], dekophony::rosella::Filterbank::Public, 961) == 0);
        CHECK(render(argv[1], dekophony::rosella::Filterbank::Captured, 448) == 0);
        return 0;
    }
    std::unique_ptr<dekophony::binaural::Renderer> renderer;
    dekophony::rosella::Options options;
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_INVALID_ARGUMENT);
    options.model_path = "missing-file-for-test.personalized_headphone";
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_HRTF_NOT_FOUND);
    options.model_path = "truncated.personalized_headphone";
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_HRTF_FORMAT);
    options.filterbank = static_cast<dekophony::rosella::Filterbank>(0);
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_INVALID_ARGUMENT);
    options.filterbank = dekophony::rosella::Filterbank::Public;
    options.profile = static_cast<dekophony::rosella::Profile>(-1);
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_INVALID_ARGUMENT);
    options.profile = dekophony::rosella::Profile::Near;
    options.tail_seconds = std::numeric_limits<double>::infinity();
    CHECK(dekophony::rosella::create(options, renderer).code() == DEKOPHONY_ERR_INVALID_ARGUMENT);
    CHECK(!renderer);
    return 0;
}
