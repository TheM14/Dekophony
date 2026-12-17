#include "runner.h"

#include <filesystem>
#include <numbers>
#include <string_view>

#include "dekophony_atmos_master.h"
#include "dekophony_eac3.h"
#include "dekophony_equal_power.h"
#include "dekophony_joc.h"
#include "dekophony_multichannel_pcm.h"
#include "dekophony_rosella.h"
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
    const auto run = [&](uint32_t threads, bool verify) {
        dekophony_joc_rebuilder* session = nullptr;
        CHECK(dekophony_joc_create(0, threads, 1473, 0, 0, &session) == DEKOPHONY_OK);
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
    };
    for (const auto requested : {1u, 2u, 4u, 8u, 16u}) {
        const auto label = "JOC 5.1, one active object, requested threads=" + std::to_string(requested) +
                           (requested == 16 ? " (capped at 15)" : "");
        measure(label.c_str(), samples, [&](bool verify) { run(requested, verify); });
    }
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

// One moving object in the first of 15 full-range slots, plus an LFE plane.
// Keep the scene storage alive for the entire synchronous call.
struct Motion {
    std::array<float, 16 * frame_samples> planes{};
    dekophony_object_state state{};
    dekophony_object_timing timing{0, 64};
    uint8_t kind = DEKOPHONY_OBJECT_DYNAMIC;
    dekophony_object_scene scene{};
    dekophony_object_frame frame{};

    explicit Motion(double amplitude) {
        for (unsigned i = 0; i < frame_samples; ++i) {
            planes[frame_samples + i] = static_cast<float>(amplitude * std::sin(2 * std::numbers::pi * i / 96));
        }
        planes[17] = 0.125f;
        dekophony_object_state_init(&state);
        scene.object_count = scene.block_count = 1;
        scene.state_count = 1;
        scene.ramp_duration_samples = timing.ramp_duration_samples;
        scene.blocks = &timing;
        scene.object_kinds = &kind;
        scene.states = &state;
        dekophony_object_frame_init(&frame);
        frame.object_count = 15;
        frame.pcm_count = planes.size();
        frame.pcm_planar = planes.data();
        frame.metadata = &scene;
    }

    Motion(const Motion&) = delete;
    Motion& operator=(const Motion&) = delete;

    const dekophony_object_frame* at(unsigned i) {
        frame.pts_samples = i * frame_samples;
        state.qx = static_cast<int32_t>(32767 * i / (frames - 1));
        return &frame;
    }
};

void speaker(const char* path) {
    identify(dekophony_equal_power_abi_version, DEKOPHONY_EQUAL_POWER_ABI_VERSION, path);
    Motion motion(0.2);
    std::array<double, 10 * frame_samples> pcm{};
    measure("Equal power 7.1.2", samples, [&](bool verify) {
        dekophony_equal_power_renderer* renderer = nullptr;
        CHECK(dekophony_equal_power_create("7.1.2", nullptr, nullptr, &renderer) == DEKOPHONY_OK);
        auto owner = own(renderer, dekophony_equal_power_destroy);
        for (unsigned i = 0; i < frames; ++i) {
            CHECK(dekophony_equal_power_render(renderer, motion.at(i), pcm.data(), pcm.size()) == DEKOPHONY_OK);
            if (!verify) { continue; }
            CHECK(power(pcm.data(), pcm.size()) > 1e-5);
            const double left = power(pcm.data(), frame_samples, 10);
            const double right = power(pcm.data() + 1, frame_samples, 10);
            if (i == 0) { CHECK(left > 0.001 && left > 4 * right); }
            if (i == frames / 2) {
                const double centre = power(pcm.data() + 2, frame_samples, 10);
                CHECK(centre > left && centre > right);
            }
            if (i == frames - 1) { CHECK(right > 0.001 && right > 4 * left); }
        }
    });
}

void rosella(const char* path, const char* model, bool captured) {
    identify(dekophony_rosella_abi_version, DEKOPHONY_ROSELLA_ABI_VERSION, path);
    Motion motion(0.2);
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    config.model_path = model;
    config.filterbank = captured ? DEKOPHONY_ROSELLA_CAPTURED : DEKOPHONY_ROSELLA_PUBLIC;
    config.tail_seconds = 0;
    measure(captured ? "Rosella Captured" : "Rosella Public", samples, [&](bool verify) {
        dekophony_rosella_renderer* renderer = nullptr;
        CHECK(dekophony_rosella_create(&config, &renderer) == DEKOPHONY_OK);
        auto owner = own(renderer, dekophony_rosella_destroy);
        auto pcm = own(dekophony_rosella_pcm_create(), dekophony_rosella_pcm_destroy);
        uint64_t total = 0;
        double left = 0, right = 0;
        for (unsigned i = 0; i <= frames; ++i) {
            const auto status = i < frames ? dekophony_rosella_render(renderer, motion.at(i), pcm.get())
                                           : dekophony_rosella_finish(renderer, pcm.get());
            CHECK(status == DEKOPHONY_OK);
            uint64_t count = 0;
            const auto* data = dekophony_rosella_pcm_data(pcm.get(), &count);
            total += count;
            if (verify && count) {
                left += power(data, count, 2);
                right += power(data + 1, count, 2);
            }
        }
        if (verify) {
            dekophony_rosella_stats stats{};
            CHECK(dekophony_rosella_get_stats(renderer, &stats) == DEKOPHONY_OK);
            CHECK(stats.input_samples == samples && stats.metadata_updates == frames);
            CHECK(stats.transitions > 1);
            // Zero requested tail still drains the synthesis filterbank.
            CHECK(total >= samples && total <= samples + 2 * DEKOPHONY_BINAURAL_BLOCK_SAMPLES);
            CHECK(left > 0 && right > 0);
        }
    });
}

// Create a private directory before handing any filenames to the exporter.
// Only clean up files belonging to this invocation, including on failed checks.
struct ExportFiles {
    const std::string dir = "bench-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string file;

    explicit ExportFiles(bool damf) : file(dir + (damf ? "/motion.atmos" : "/motion.wav")) {
        CHECK(std::filesystem::create_directory(dir));
    }
    ~ExportFiles() {
        std::error_code ec;
        for (const auto* suffix : {"", ".audio", ".metadata"}) {
            std::filesystem::remove(file + suffix, ec);
        }
        std::filesystem::remove(dir, ec);
    }
};

void master(const char* path, bool damf) {
    identify(dekophony_atmos_master_abi_version, DEKOPHONY_ATMOS_MASTER_ABI_VERSION, path);
    namespace fs = std::filesystem;
    Motion motion(1.25);  // Exercise programme-wide attenuation before PCM24 quantization.
    dekophony_atmos_master_config config;
    dekophony_atmos_master_config_init(&config);
    config.format = damf ? 1 : 0;
    const ExportFiles files(damf);
    const auto& file = files.file;
    measure(damf ? "DAMF 0.1" : "ADM BWF 5.1", samples, [&](bool verify) {
        dekophony_atmos_master* writer = nullptr;
        CHECK(dekophony_atmos_master_open(file.c_str(), &config, &writer) == DEKOPHONY_OK);
        auto owner = own(writer, dekophony_atmos_master_destroy);
        for (unsigned i = 0; i < frames; ++i) {
            CHECK(dekophony_atmos_master_write(writer, motion.at(i)) == DEKOPHONY_OK);
        }
        CHECK(dekophony_atmos_master_finalize(writer) == DEKOPHONY_OK);
        if (verify) {
            dekophony_atmos_master_stats stats{};
            CHECK(dekophony_atmos_master_get_stats(writer, &stats) == DEKOPHONY_OK);
            CHECK(stats.samples == samples && stats.tracks == (damf ? 16u : 21u));
            CHECK(stats.bed_layout && std::string_view(stats.bed_layout) == (damf ? "0.1" : "5.1"));
            CHECK(stats.transitions > 15 && stats.input_peak > 1.0 && stats.attenuation_db > 0);
            CHECK(std::abs(20 * std::log10(stats.output_peak) + 0.1) < 0.01);
            CHECK(std::abs(20 * std::log10(stats.input_peak / stats.output_peak) - stats.attenuation_db) < 0.01);
            CHECK(fs::file_size(damf ? file + ".audio" : file) >= samples * stats.tracks * 3);
            if (damf) { CHECK(fs::file_size(file) && fs::file_size(file + ".metadata")); }
        }
    });
}

}  // namespace
}  // namespace bench

int main(int argc, char** argv) try {
    CHECK(argc == 3 || argc == 4);
    const std::string_view name = argv[1];
    if (name == "pcm") { bench::multichannel(argv[2]); }
    else if (name == "joc") { bench::joc(argv[2]); }
    else if (name == "ffmpeg") { bench::ffmpeg(argv[2]); }
    else if (name == "speaker") { bench::speaker(argv[2]); }
    else if (name == "adm" || name == "damf") { bench::master(argv[2], name == "damf"); }
    else if (name == "rosella_public" || name == "rosella_captured") {
        CHECK(argc == 4);
        bench::rosella(argv[2], argv[3], name == "rosella_captured");
    } else { throw std::runtime_error("unknown benchmark"); }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
