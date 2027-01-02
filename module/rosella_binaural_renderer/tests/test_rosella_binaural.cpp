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

// Compare live switching to independent, static, sample-gated renders. A
// change one sample before the internal chunk boundary exercises both tails.
int modes(dekophony::rosella::Options options) {
    using namespace dekophony;
    using Mode = audio::BinauralMode;
    constexpr unsigned chunk = 64 * 1536;
    constexpr unsigned n = chunk + 1001;
    auto frame = impulse(0, n, 2);
    frame.object_delay_samples = 7;
    auto& scene = *frame.metadata;
    // The second declaration is LFE, so the last declaration maps to plane 2.
    scene.objects.resize(3);
    scene.object_count = 3;
    scene.objects[1].kind = audio::ObjectKind::kBed;
    scene.program.bed_labels = {audio::BedChannel::kLeft, audio::BedChannel::kLfe};
    scene.blocks = {{0, 0}, {10, 512}, {10, 0}, {11, 0}, {24, 0}, {chunk - 8, 0}, {chunk + 2, 0}};
    scene.block_count = static_cast<unsigned>(scene.blocks.size());
    for (auto& object : scene.objects) { object.blocks.resize(scene.block_count); }
    auto& a = scene.objects[0].blocks;
    auto& b = scene.objects[2].blocks;
    for (auto& block : a) { block.render.qx = 0; }
    a[0].render.binaural_mode = Mode::Far;
    a[1].render.binaural_mode = Mode::Mid;
    a[2].render.binaural_mode = Mode::Off;  // last at t=17, left only
    a[3].render.binaural_mode = Mode::Near;
    a[4].render.binaural_mode = Mode::Far;
    a[5].render.binaural_mode = Mode::Off;
    a[6].render.binaural_mode = Mode::Mid;
    b[4].render.binaural_mode = Mode::Off;  // centre, held until t=chunk+9
    b[6].render.binaural_mode = Mode::Near;
    for (unsigned i = 0; i < n; ++i) {
        frame.pcm_planar[n + i] = static_cast<float>(0.1 * std::cos(i * 0.21));
        frame.pcm_planar[2 * n + i] = static_cast<float>(0.2 * std::cos(i * 0.03));
    }
    frame.pcm_planar[23] = 0.125f;
    options.profile = rosella::Profile::Near;
    std::unique_ptr<binaural::Renderer> renderer;
    CHECK(rosella::create(options, renderer).ok());
    std::vector<double> actual, tail;
    CHECK(renderer->render(frame, actual).ok() && !actual.empty());
    CHECK(renderer->finish(tail).ok());
    actual.insert(actual.end(), tail.begin(), tail.end());
    CHECK(renderer->stats().transitions == 0);

    std::vector<double> expected(actual.size());
    for (auto& object : scene.objects) {
        for (auto& block : object.blocks) { block.render.binaural_mode.reset(); }
    }
    for (auto mode : {Mode::Near, Mode::Mid, Mode::Far}) {
        auto gated = frame;
        if (mode != Mode::Near) { gated.pcm_planar[23] = 0; }
        for (unsigned i = 0; i < n; ++i) {
            const auto first = i < 17 ? Mode::Far : i == 17 ? Mode::Off : i < 31 ? Mode::Near
                               : i < chunk - 1 ? Mode::Far : i < chunk + 9 ? Mode::Off : Mode::Mid;
            const auto second = i < 31 || i >= chunk + 9 ? Mode::Near : Mode::Off;
            if (first != mode) { gated.pcm_planar[n + i] = 0; }
            if (second != mode) { gated.pcm_planar[2 * n + i] = 0; }
            if (mode == Mode::Near) {
                if (first == Mode::Off) { expected[i * 2] += frame.pcm_planar[n + i]; }
                if (second == Mode::Off) {
                    const auto dry = frame.pcm_planar[2 * n + i] * std::sqrt(0.5);
                    expected[i * 2] += dry;
                    expected[i * 2 + 1] += dry;
                }
            }
        }
        options.profile = static_cast<rosella::Profile>(mode);
        if (mode == Mode::Near) {
            CHECK(renderer->reset().ok());  // must drop all prior modes and dry samples
        } else {
            CHECK(rosella::create(options, renderer).ok());
        }
        std::vector<double> result;
        CHECK(renderer->render(gated, result).ok() && renderer->finish(tail).ok());
        result.insert(result.end(), tail.begin(), tail.end());
        CHECK(result.size() == expected.size());
        for (std::size_t j = 0; j < result.size(); ++j) { expected[j] += result[j]; }
    }
    for (std::size_t j = 0; j < actual.size(); ++j) {
        CHECK(std::abs(actual[j] - expected[j]) < 1e-10);
    }
    return 0;
}

// Split a non-silent hop across calls and cross the 1536-slot chunk mid-frame.
// Opposite-polarity inputs at different positions must keep independent histories.
int split_stream(dekophony::rosella::Options options) {
    using namespace dekophony;
    constexpr unsigned chunk = 64 * 1536;
    constexpr unsigned samples = chunk + 513;
    auto frame = impulse(0, samples, 2);
    auto& objects = frame.metadata->objects;
    objects[0].blocks[0].render.qx = 0;
    objects[1].blocks[0].render.qx = 32767;
    for (unsigned n = 0; n < samples; ++n) {
        const auto value = static_cast<float>(0.2 * std::cos(n * 0.03));
        frame.pcm_planar[samples + n] = value;
        frame.pcm_planar[2 * samples + n] = -value;
    }

    // Check a partial last hop and enough tail to drain all analysis history.
    options.tail_seconds = 0.07;
    std::unique_ptr<binaural::Renderer> renderer;
    CHECK(rosella::create(options, renderer).ok());
    std::vector<double> reference, result, part;
    CHECK(renderer->render(frame, reference).ok());
    CHECK(renderer->finish(part).ok());
    reference.insert(reference.end(), part.begin(), part.end());
    CHECK(std::any_of(reference.begin(), reference.end(), [](double v) { return std::abs(v) > 1e-6; }));

    CHECK(renderer->reset().ok());
    unsigned start = 0;
    for (unsigned end : {1u, 63u, 65u, 513u, 1023u, chunk - 1, chunk + 17, samples}) {
        auto piece = impulse(start, end - start, 2);
        if (start == 0) { piece.metadata = frame.metadata; }
        for (unsigned c = 0; c < 3; ++c) {
            std::copy_n(frame.pcm_planar.data() + c * samples + start, end - start,
                        piece.pcm_planar.data() + c * (end - start));
        }
        CHECK(renderer->render(piece, part).ok());
        result.insert(result.end(), part.begin(), part.end());
        start = end;
    }
    CHECK(renderer->finish(part).ok());
    result.insert(result.end(), part.begin(), part.end());
    CHECK(result == reference);
    return 0;
}

int render(const char* path, dekophony::rosella::Filterbank bank, unsigned delay) {
    dekophony::rosella::Options options;
    options.model_path = path;
    options.filterbank = bank;
    options.tail_seconds = 0.02;
    CHECK(modes(options) == 0);
    CHECK(split_stream(options) == 0);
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
