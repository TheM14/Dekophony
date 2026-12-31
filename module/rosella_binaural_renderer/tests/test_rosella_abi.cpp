#include "dekophony_rosella.h"

#include <cstdio>
#include <cstring>

#include "dekophony/object_audio_abi.h"
#include "dekophony/rosella_binaural.h"

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; \
} } while (false)

namespace {

bool matches(const dekophony_rosella_pcm* buffer, const std::vector<double>& expected) {
    uint64_t pairs = 0;
    const auto* data = dekophony_rosella_pcm_data(buffer, &pairs);
    if (pairs * 2 != expected.size()) { return false; }
    if (expected.empty()) { return data == nullptr; }
    return data && std::memcmp(data, expected.data(), expected.size() * sizeof(double)) == 0;
}

int compare(const char* model, uint32_t bank) {
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    config.model_path = model;
    config.filterbank = bank;
    config.tail_seconds = 0;
    dekophony_rosella_renderer* renderer = nullptr;
    CHECK(dekophony_rosella_create(&config, &renderer) == DEKOPHONY_OK);
    auto* batch = dekophony_rosella_pcm_create();
    auto* tail = dekophony_rosella_pcm_create();
    CHECK(batch && tail);

    dekophony::rosella::Options options;
    options.model_path = model;
    options.filterbank = static_cast<dekophony::rosella::Filterbank>(bank);
    options.tail_seconds = 0;
    std::unique_ptr<dekophony::binaural::Renderer> reference;
    std::string summary;
    CHECK(dekophony::rosella::create(options, reference, &summary).ok());
    CHECK(summary == dekophony_rosella_model_summary(renderer));

    dekophony::audio::ObjectAudioFrame frame;
    frame.object_count = 1;
    frame.pcm_planar.resize(2 * frame.frame_samples);
    frame.pcm_planar[frame.frame_samples] = 0.25f;
    auto& scene = frame.metadata.emplace();
    scene.object_count = scene.block_count = 1;
    scene.blocks.resize(1);
    scene.objects.resize(1);
    scene.objects[0].blocks.emplace_back().render.qx = 8192;
    scene.objects[0].blocks[0].render.binaural_mode = dekophony::audio::BinauralMode::Far;
    scene.blocks.push_back({37, 0});
    scene.block_count = 2;
    scene.objects[0].blocks.push_back(scene.objects[0].blocks[0]);
    scene.objects[0].blocks[1].render.binaural_mode = dekophony::audio::BinauralMode::Off;

    dekophony::audio::abi::FrameWriter writer;
    dekophony_object_frame wire{};
    std::vector<double> stereo, end;
    for (unsigned i = 0; i < 64; ++i) {
        CHECK(writer.write(frame.view(), wire) == DEKOPHONY_OK);
        if (i == 0) {
            ++wire.abi_version;
            CHECK(dekophony_rosella_render(renderer, &wire, batch) == DEKOPHONY_ERR_NOT_SUPPORTED);
            --wire.abi_version;
        }
        CHECK(dekophony_rosella_render(renderer, &wire, batch) == DEKOPHONY_OK);
        CHECK(reference->render(frame, stereo).ok() && matches(batch, stereo));
        frame.metadata.reset();
        frame.pts_samples += frame.frame_samples;
    }
    CHECK(!stereo.empty());
    CHECK(dekophony_rosella_finish(renderer, tail) == DEKOPHONY_OK);
    CHECK(reference->finish(end).ok() && !end.empty() && matches(tail, end));
    dekophony_rosella_stats stats{};
    CHECK(dekophony_rosella_get_stats(renderer, &stats) == DEKOPHONY_OK);
    CHECK(stats.latency_samples == reference->stats().latency_samples && stats.metadata_updates == 1);
    CHECK(stats.input_samples == frame.pts_samples && stats.transitions == reference->stats().transitions);
    CHECK(dekophony_rosella_reset(renderer) == DEKOPHONY_OK);
    CHECK(dekophony_rosella_get_stats(renderer, &stats) == DEKOPHONY_OK && !stats.input_samples);
    dekophony_rosella_destroy(renderer);
    CHECK(matches(batch, stereo) && matches(tail, end));  // two outstanding writer jobs
    dekophony_rosella_pcm_destroy(batch);
    dekophony_rosella_pcm_destroy(tail);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    CHECK(dekophony_rosella_abi_version() == DEKOPHONY_ROSELLA_ABI_VERSION);
    if (argc == 2) {
        CHECK(compare(argv[1], DEKOPHONY_ROSELLA_PUBLIC) == 0);
        CHECK(compare(argv[1], DEKOPHONY_ROSELLA_CAPTURED) == 0);
        return 0;
    }
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    dekophony_rosella_renderer* renderer = nullptr;
    ++config.abi_version;
    CHECK(dekophony_rosella_create(&config, &renderer) == DEKOPHONY_ERR_NOT_SUPPORTED);
    --config.abi_version;
    config.model_path = "missing-rosella-model-for-test.personalized_headphone";
    CHECK(dekophony_rosella_create(&config, &renderer) == DEKOPHONY_ERR_HRTF_NOT_FOUND);
    CHECK(!renderer && *dekophony_rosella_last_error(nullptr));
    CHECK(dekophony_rosella_reset(nullptr) == DEKOPHONY_ERR_INVALID_ARGUMENT);
    return 0;
}
