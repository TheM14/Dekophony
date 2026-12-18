#include "dekophony/eac3_decoder.h"
#include "dekophony/eac3_file_input.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(int argc, char** argv) {
    using namespace dekophony::audio;
    CorePcmFrame pcm;
    bool eof = false;
    if (argc == 2) {
        // The optional CTest fixture encodes a 5.1 sine with energy only in FL.
        dekophony::decoder::ElementaryFile input(argv[1], nullptr, nullptr);
        CHECK(!input.needs_demux() && input.prepare().ok());
        CHECK(dekophony::decoder::count_audio_frames(input.path()) == 4);
        dekophony::decoder::SyncframeFile syncframes(input.path());
        dekophony::eac3::Frame frame;
        for (unsigned f = 0; f < 4; ++f) {
            CHECK(syncframes.next(frame) && frame.audio_frame_index == f);
        }
        CHECK(!syncframes.next(frame) && syncframes.status().ok());

        auto decoder = dekophony::decoder::make_default_decoder();
        CHECK(decoder->check().ok());
        CHECK(decoder->open({argv[1], CoreLayout::Surround51, 4}).ok());
        double peak = 0;
        for (unsigned f = 0; f < 4; ++f) {
            CHECK(decoder->read(pcm, eof).ok() && !eof);
            CHECK(pcm.valid() && pcm.layout == CoreLayout::Surround51);
            CHECK(pcm.pts_samples == kFrameSamples * f);
            for (std::size_t i = 0; i < pcm.interleaved.size(); ++i) {
                const double value = std::abs(pcm.interleaved[i]);
                CHECK(std::isfinite(value));
                if (i % 6 == 0) { peak = std::max(peak, value); }
                else { CHECK(value < 0.0001); }
            }
        }
        CHECK(peak > 0.01);
        CHECK(decoder->read(pcm, eof).ok() && eof);
        CHECK(decoder->open({argv[1], CoreLayout::Surround51, 4, 0, 0, 1}).ok());
        CHECK(decoder->read(pcm, eof).ok() && !eof && pcm.pts_samples == 0);
        CHECK(decoder->read(pcm, eof).ok() && eof);
        CHECK(!decoder->open({argv[1], CoreLayout::Surround51, 4, -1}).ok());
        CHECK(!decoder->open({argv[1], CoreLayout::Surround51, 4, 0, 1}).ok());
        CHECK(decoder->open({argv[1], CoreLayout::Surround51, 1}).ok());
        CHECK(!decoder->read(pcm, eof).ok());
        CHECK(decoder->open({argv[1], CoreLayout::Surround51, 5}).ok());
        for (int i = 0; i < 4; ++i) { CHECK(decoder->read(pcm, eof).ok() && !eof); }
        CHECK(!decoder->read(pcm, eof).ok());
        CHECK(decoder->open({argv[1], CoreLayout::Surround51, 4, 0, 0, 1}).ok());
        CHECK(decoder->read(pcm, eof).ok() && !eof);
        CHECK(decoder->read(pcm, eof).ok() && eof);
        decoder->close();
        CHECK(!decoder->read(pcm, eof).ok());
        CHECK(!decoder->open({argv[1], CoreLayout::Rear71, 4}).ok());
        return 0;
    }

    const char* path = "test_core_pcm.f32le";
    auto decoder = dekophony::decoder::make_pcm_reader(path);
    CHECK(!decoder->read(pcm, eof).ok());
    CHECK(!decoder->open({}).ok());
    for (auto layout : {CoreLayout::Surround51, CoreLayout::Rear71,
                        CoreLayout::Height512, CoreLayout::Top512}) {
        const auto count = channels(layout) * kFrameSamples;
        std::vector<float> input(2 * count);
        for (unsigned i = 0; i < input.size(); ++i) { input[i] = i / 32768.0f; }
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(input.data()), input.size() * sizeof(float));
        file.close();
        CHECK(!decoder->open({{}, layout, 3}).ok());
        CHECK(decoder->open({{}, layout, 3, 0, 0, 1}).ok());
        CHECK(decoder->read(pcm, eof).ok() && !eof && pcm.pts_samples == 0);
        CHECK(decoder->read(pcm, eof).ok() && eof);
        CHECK(decoder->open({{}, layout, 2}).ok());
        for (unsigned i = 0; i < 2; ++i) {
            CHECK(decoder->read(pcm, eof).ok() && !eof);
            CHECK(pcm.valid() && pcm.layout == layout && pcm.pts_samples == i * kFrameSamples);
            CHECK(std::equal(pcm.interleaved.begin(), pcm.interleaved.end(), input.begin() + i * count));
        }
        CHECK(decoder->read(pcm, eof).ok() && eof);
        CHECK(decoder->read(pcm, eof).ok() && eof);
        decoder->close();
        CHECK(std::remove(path) == 0);
    }
    return 0;
}
