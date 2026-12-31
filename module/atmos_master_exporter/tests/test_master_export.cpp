#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

#include "dekophony/atmos_master_exporter.h"
#include "dekophony_version.h"

namespace {
namespace fs = std::filesystem;
namespace ex = dekophony::atmos;
namespace audio = dekophony::audio;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x); } while (false)

std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::uint64_t number(const std::string& data, std::size_t pos, int n, bool big = false) {
    std::uint64_t result = 0;
    for (int i = 0; i < n; ++i) {
        result = (result << 8) | static_cast<unsigned char>(data.at(pos + (big ? i : n - i - 1)));
    }
    return result;
}

std::string hex8(unsigned value) {
    char s[9];
    std::snprintf(s, sizeof(s), "%08x", value);
    return s;
}

audio::ObjectAudioFrame fixture() {
    audio::ObjectAudioFrame frame;
    frame.object_count = 15;
    frame.frame_samples = 513; // odd data lengths exercise the RIFF pad
    frame.pcm_planar.resize(frame.frame_samples * 16);
    for (std::size_t c = 0; c < 16; ++c) {
        for (unsigned n = 0; n < frame.frame_samples; ++n) {
            const float value = static_cast<float>(c + 1) / 16.0f;
            frame.pcm_planar[c * frame.frame_samples + n] = n % 2 ? -value : value;
        }
    }
    frame.outer_offset = -17;
    frame.object_delay_samples = 49;
    auto& scene = frame.metadata.emplace();
    scene.object_count = 16;
    scene.block_count = 3;
    scene.blocks = {{0, 0}, {80, 64}, {192, 90}};
    scene.program.bed_labels = {audio::BedChannel::kLeft, audio::BedChannel::kLfe};
    scene.objects.resize(16);
    for (auto& object : scene.objects) { object.blocks.resize(3); }
    scene.objects[0].kind = scene.objects[1].kind = audio::ObjectKind::kBed;
    scene.has_trim = true;
    scene.trim.object_count = 16;
    scene.trim.disable_per_object[2] = true;
    auto& blocks = scene.objects[2].blocks;
    auto& first = blocks[0].render;
    first.qx = 0;
    first.zone_idx = 1;
    first.snap = true;
    first.size_mode = 2;
    first.size_q[1] = 32767;
    auto& second = blocks[1].render;
    second = first;
    second.qx = 32767;
    second.qy = 32767;
    second.qz = 32767;
    blocks[2].render = second;
    blocks[2].render.gain_q = 2048;
    for (auto& b : scene.objects[15].blocks) { b.render.not_active = true; }
    return frame;
}

void check_pcm(const std::string& data, std::size_t offset, bool big,
               unsigned beds, const audio::ObjectAudioFrame& frame, double gain = 1.0) {
    const unsigned lfe = beds == 1 ? 0 : 3;
    for (unsigned n = 0; n < frame.frame_samples; ++n) {
        for (unsigned t = 0; t < beds + 15; ++t) {
            const float v = t >= beds ? frame.plane(t - beds + 1)[n] : t == lfe ? frame.plane(0)[n] : 0;
            const auto expected = static_cast<std::int32_t>(static_cast<float>(v * gain) * 8388607.0f);
            CHECK(number(data, offset, 3, big) == (static_cast<unsigned>(expected) & 0xffffffu));
            offset += 3;
        }
    }
}

void check_peak_protection(const ex::Options& options, unsigned beds,
                           const audio::ObjectAudioFrame& source) {
    const bool damf = options.format == ex::Format::Damf;
    const std::string path = damf ? "levels.atmos" : "levels.wav";
    const std::size_t offset = damf ? 68 : 80;
    const std::size_t stride = (beds + 15) * 3;
    constexpr double target = 0.9885530946569389; // -0.1 dBFS
    ex::MasterExporter writer;
    std::string metadata;
    // The last sample of a long, differently sized frame can set the gain for
    // every preceding sample. Exercise both signs, the LFE and the last object.
    struct Peaks { float first, last; };
    const Peaks cases[] = {{1.0f, -2.0f}, {1.5f, 2.0f}, {2.0f, 0.5f},
                           {1.0f, std::nextafter(1.0f, 2.0f)}, {1.0f, 1.0f},
                           {0.995f, 0.0f}, {0.0f, 0.0f}};
    for (const auto [initial, last] : cases) {
        auto first = source;
        for (float& value : first.pcm_planar) { value *= initial; }
        audio::ObjectAudioFrame tail;
        tail.pts_samples = first.frame_samples;
        tail.frame_samples = 4101;
        tail.object_count = 15;
        tail.pcm_planar.resize(16 * tail.frame_samples);
        const std::size_t plane = last < 0 ? 15 : 0;
        tail.pcm_planar[(plane + 1) * tail.frame_samples - 1] = last;
        CHECK(writer.open(path, options).ok());
        CHECK(writer.stats().input_peak == 0 && writer.stats().attenuation_db == 0);
        CHECK(writer.write(first).ok() && writer.stats().input_peak == initial);
        CHECK(writer.write(tail).ok() && writer.finalize().ok());
        CHECK(!fs::exists(path + ".spool.f32"));
        const double peak = std::max(initial, std::abs(last));
        const double gain = peak > 1.0 ? target / peak : 1.0;
        CHECK(writer.stats().input_peak == peak);
        CHECK(std::abs(writer.stats().attenuation_db + 20.0 * std::log10(gain)) < 1e-10);
        CHECK(writer.stats().output_peak == static_cast<float>(peak * gain));
        const auto data = read_file(damf ? path + ".audio" : path);
        check_pcm(data, offset, damf, beds, first, gain);
        check_pcm(data, offset + first.frame_samples * stride, damf, beds, tail, gain);
        const auto end = offset + stride * (first.frame_samples + tail.frame_samples);
        const auto description = damf ? read_file(path + ".metadata") : data.substr(end + (end & 1));
        if (metadata.empty()) { metadata = description; }
        CHECK(!metadata.empty() && metadata == description);
        CHECK(fs::remove(path));
        if (damf) {
            CHECK(fs::remove(path + ".audio") && fs::remove(path + ".metadata"));
        }
    }
}

void check_adm(const ex::Options& options, unsigned beds, const audio::ObjectAudioFrame& frame) {
    const auto tracks = beds + 15;
    const std::string path = "test_export.wav";
    ex::MasterExporter writer;
    CHECK(writer.open(path, options).ok());
    CHECK(writer.stats().tracks == 0);
    CHECK(writer.write(frame).ok());
    CHECK(writer.stats().tracks == tracks);
    CHECK(!writer.write(frame).ok()); // duplicate PTS
    CHECK(writer.finalize().ok());
    CHECK(writer.stats().samples == frame.frame_samples && writer.stats().transitions == 15);
    const auto file = read_file(path);
    CHECK(fs::remove(path));
    const auto size = tracks * frame.frame_samples * 3;
    CHECK(file.starts_with("RF64") && number(file, 20, 8) == file.size() - 8);
    CHECK(number(file, 28, 8) == size && number(file, 36, 8) == frame.frame_samples);
    CHECK(number(file, 58, 2) == tracks && number(file, 60, 4) == 48000);
    CHECK(number(file, 64, 4) == 48000u * tracks * 3 && number(file, 68, 2) == tracks * 3);
    CHECK(number(file, 70, 2) == 24 && number(file, 76, 4) == size);
    check_pcm(file, 80, false, beds, frame);
    std::size_t offset = 80 + size + (size & 1u);
    auto chunk = [&](const char* name) {
        CHECK(file.substr(offset, 4) == name);
        const auto length = static_cast<std::size_t>(number(file, offset + 4, 4));
        const auto body = file.substr(offset + 8, length);
        offset += 8 + length + (length & 1u);
        return body;
    };
    const auto xml = chunk("axml");
    const auto chna = chunk("chna");
    const auto dbmd = chunk("dbmd");
    // Skip the version and segment 7, including its header and checksum.
    CHECK(number(dbmd, 4, 1) == 7);
    const auto segment9 = 4 + 3 + number(dbmd, 5, 2) + 1;
    CHECK(number(dbmd, segment9, 1) == 9);
    const auto length = number(dbmd, segment9 + 1, 2);
    CHECK(length == 248);
    const auto body = segment9 + 3;
    std::string tool = "Dekophony";
    tool.resize(32, '\0');
    CHECK(dbmd.substr(body, 32) == tool && dbmd.substr(body + 32, 32) == tool);
    auto sum = length;
    for (std::size_t i = 0; i <= length; ++i) {
        sum += static_cast<unsigned char>(dbmd.at(body + i));
    }
    CHECK((sum & 0xffu) == 0);
    CHECK(offset == file.size());
    CHECK(xml.find("audioProgrammeName=\"Atmos_Master\"") != std::string::npos);
    CHECK(xml.find("<DolbyAtmosMasterFile>") != std::string::npos);
    CHECK(xml.find("<depth>1.000000</depth>") != std::string::npos);
    CHECK(xml.find(beds == 6 ? "RC_Ls</" : "RC_Lss</") != std::string::npos);
    CHECK((xml.find("RC_Lts</") != std::string::npos) == (beds == 10));
    CHECK((xml.find("-0.3639700000") != std::string::npos) == (beds == 6));
    CHECK(chna.size() == 4 + tracks * 40 && number(chna, 0, 2) == tracks);
    CHECK(number(chna, 2, 2) == tracks);
    const auto seg = dbmd.find(std::string("\xbd\x6f\x72\xf8", 4));
    CHECK(seg != std::string::npos && number(dbmd, seg + 4, 1) == tracks);
    for (unsigned i = 0; i < tracks; ++i) {
        const auto row = 4 + 40 * i;
        CHECK(number(chna, row, 2) == i + 1);
        const auto uid = "ATU_" + hex8(i + 1);
        CHECK(chna.substr(row + 2, 12) == uid);
        CHECK(chna.substr(row + 14, 7) == (i < beds ? "AT_0001" : "AT_0003"));
        CHECK(xml.find("<audioTrackUIDRef>" + uid + "</audioTrackUIDRef>") != std::string::npos);
        CHECK(xml.find("<audioTrackUID UID=\"" + uid + "\"") != std::string::npos);
        const auto expected = i == 3 ? 0u : static_cast<unsigned>(options.binaural_mode);
        CHECK(number(dbmd, seg + 142 + tracks + i, 1) == expected);
    }
}

void check_damf(const ex::Options& options, unsigned beds, const audio::ObjectAudioFrame& frame,
                const char* mode_name) {
    const std::string path = "test #1.atmos";
    const auto tracks = beds + 15;
    {
        ex::MasterExporter writer;
        CHECK(writer.open("test #1", options).ok());
        CHECK(writer.stats().tracks == 0);
        auto malformed = frame;
        malformed.pcm_planar.pop_back();
        CHECK(!writer.write(malformed).ok());
        CHECK(writer.write(frame).ok());
        CHECK(writer.stats().tracks == tracks);
        CHECK(!writer.write(frame).ok());
        auto continuation = frame;
        continuation.metadata.reset();
        continuation.pts_samples = frame.frame_samples;
        CHECK(writer.write(continuation).ok());
        CHECK(writer.finalize().ok());
        CHECK(writer.stats().samples == 2 * frame.frame_samples);
        CHECK(writer.stats().transitions == 19); // 15 initial states, 1 position ramp, 3 gain steps
    }
    const auto caf = read_file(path + ".audio");
    const auto manifest = read_file(path);
    CHECK(manifest.find("    creationTool: Dekophony\n"
                        "    creationToolVersion: " DEKOPHONY_VERSION_STRING "\n") != std::string::npos);
    const auto metadata = read_file(path + ".metadata");
    for (const auto* suffix : {".audio", ".metadata", ""}) { CHECK(fs::remove(path + suffix)); }
    CHECK(!fs::exists(path + ".writing"));
    CHECK(caf.starts_with("caff") && caf.substr(28, 4) == "lpcm");
    CHECK(number(caf, 32, 4, true) == 0 && number(caf, 36, 4, true) == tracks * 3);
    CHECK(number(caf, 44, 4, true) == tracks && number(caf, 48, 4, true) == 24);
    CHECK(number(caf, 56, 8, true) == caf.size() - 64);
    CHECK(caf.size() == 68 + 2 * tracks * 3 * frame.frame_samples);
    check_pcm(caf, 68, true, beds, frame);
    check_pcm(caf, 68 + tracks * 3 * frame.frame_samples, true, beds, frame);
    CHECK(manifest.find("audio: \"test #1.atmos.audio\"") != std::string::npos);
    CHECK(manifest.find("channel: LFE\n            ID: 3\n") != std::string::npos);
    CHECK((manifest.find("channel: Ls\n") != std::string::npos) == (beds == 6));
    CHECK((manifest.find("channel: Lss\n") != std::string::npos) == (beds >= 8));
    const unsigned id = beds == 1 ? 10 : beds;
    CHECK(manifest.find("objects:\n      - ID: " + std::to_string(id) + "\n") != std::string::npos);
    // Check each initial event separately. ID 3 is LFE even in a one-track bed.
    for (unsigned i = 0; i < tracks; ++i) {
        const auto event_id = i < beds ? (beds == 1 ? 3u : i) : id + (i - beds);
        const auto begin = metadata.find("  - ID: " + std::to_string(event_id) + "\n    samplePos: 0\n");
        CHECK(begin != std::string::npos);
        const auto end = metadata.find("  - ID:", begin + 1);
        const std::string expected = event_id == 3 ? "off" : mode_name;
        CHECK(metadata.find("    binauralRenderMode: " + expected + "\n", begin) < end);
    }
    const auto start = metadata.find("  - ID: " + std::to_string(id + 1) + "\n");
    CHECK(start != std::string::npos);
    const auto first = metadata.substr(start, metadata.find("  - ID:", start + 1) - start);
    CHECK(first.find("pos: [-1, 1, 0]") != std::string::npos);
    CHECK(first.find("zones: no back\n    size: 1") != std::string::npos);
    CHECK(first.find("trimBypass: true") != std::string::npos);
    CHECK(metadata.find("active: false") != std::string::npos);
    CHECK(metadata.find("gain: -inf") != std::string::npos);
    // 80 - 17 + 49 = 112, ties go to the earlier multiple of 32.
    CHECK(metadata.find("samplePos: 96\n    active: true\n    pos: [1, -1, 1]") != std::string::npos);
    CHECK(metadata.find("rampLength: 64") != std::string::npos);
    CHECK(metadata.find("samplePos: 224\n") != std::string::npos);
    CHECK(metadata.find("samplePos: 288\n") != std::string::npos);
    CHECK(metadata.find("samplePos: 314\n") != std::string::npos);
    CHECK(metadata.find("gain: -6.02059") != std::string::npos);
}

void check_rollback(const audio::ObjectAudioFrame& frame) {
    const std::string path = "test_failure.atmos";
    CHECK(fs::create_directory(path + ".metadata"));
    std::ofstream(path + ".audio", std::ios::binary) << "prior";
    {
        ex::MasterExporter writer;
        ex::Options options;
        options.format = ex::Format::Damf;
        CHECK(writer.open(path, options).ok());
        CHECK(writer.write(frame).ok());
        CHECK(!writer.finalize().ok());
    }
    CHECK(!fs::exists(path) && !fs::exists(path + ".writing"));
    CHECK(!fs::exists(path + ".spool.f32"));
    CHECK(read_file(path + ".audio") == "prior");
    CHECK(fs::remove(path + ".audio"));
    CHECK(fs::remove(path + ".metadata"));
}

void check_lifecycle(const audio::ObjectAudioFrame& frame) {
    ex::MasterExporter writer;
    ex::Options options;
    options.bed_layout = "0.1";
    CHECK(writer.open("invalid.wav", options).code() == DEKOPHONY_ERR_LAYOUT_UNSUPPORTED);
    CHECK(!fs::exists("invalid.wav"));
    options.format = ex::Format::Damf;
    options.bed_layout = "";
    CHECK(!ex::validation_errors(options).empty());
    options.bed_layout.reset();
    options.trajectory_mode = ex::TrajectoryMode::Dense64;
    CHECK(!ex::validation_errors(options).empty());
    CHECK(!writer.write(frame).ok() && !writer.finalize().ok());
    for (auto format : {ex::Format::AdmBwf, ex::Format::Damf}) {
        const bool damf = format == ex::Format::Damf;
        options = {};
        options.format = format;
        const std::string path = damf ? "cancel.atmos" : "cancel.wav";
        const auto spool = path + ".spool.f32";
        std::ofstream(spool, std::ios::binary) << "prior";
        CHECK(writer.open(path, options).code() == DEKOPHONY_ERR_OUTPUT_OPEN);
        CHECK(read_file(spool) == "prior" && fs::remove(spool));
        CHECK(writer.open(path, options).ok());
        CHECK(writer.stats().bed_layout == (damf ? "0.1" : "5.1"));
        CHECK(!writer.open(path, options).ok() && !writer.finalize().ok());
        auto bad = frame;
        bad.sample_rate = 44100;
        CHECK(!writer.write(bad).ok());
        bad = frame;
        bad.outer_offset = std::numeric_limits<std::int64_t>::min();
        CHECK(!writer.write(bad).ok());
        bad = frame;
        bad.pts_samples = 1;
        CHECK(!writer.write(bad).ok());
        bad = frame;
        bad.pcm_planar.front() = 12.0f;
        for (float value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
            bad.pcm_planar.back() = value;
            CHECK(writer.write(bad).code() == DEKOPHONY_ERR_INVALID_ARGUMENT);
        }
        CHECK(writer.stats().samples == 0 && writer.stats().input_peak == 0.0);
        CHECK(writer.write(frame).ok());
        bad = frame;
        bad.pts_samples = frame.frame_samples;
        bad.object_count = 14;
        bad.pcm_planar.resize(15 * bad.frame_samples);
        CHECK(!writer.write(bad).ok()); // cannot change track count mid-master
        writer.abort();
        CHECK(!writer.finalize().ok());
        CHECK(!fs::exists(path) && !fs::exists(path + ".writing") && !fs::exists(spool));
    }
}

void check_fixed_input_bed(audio::ObjectAudioFrame frame) {
    auto& scene = frame.metadata.emplace();
    scene.program.content_bed = true;
    scene.program.bed_labels = {audio::BedChannel::kLfe, audio::BedChannel::kRightRearSurround};
    scene.object_count = scene.program.num_bed_objects = 2;
    scene.block_count = 1;
    scene.blocks.resize(1);
    scene.objects.resize(2);
    for (auto& object : scene.objects) {
        object.kind = audio::ObjectKind::kBed;
        object.blocks.resize(1);
    }

    // Both formats retain the rear-right position in object 1, even if the
    // chosen output bed does not have a rear pair.
    ex::MasterExporter writer;
    CHECK(writer.open("fixed.wav").ok());
    CHECK(writer.write(frame).ok() && writer.finalize().ok());
    const auto adm = read_file("fixed.wav");
    CHECK(fs::remove("fixed.wav"));
    const auto object = adm.find("audioChannelFormatName=\"JOC_Object_1\"");
    CHECK(object != std::string::npos);
    const auto end = adm.find("</audioChannelFormat>", object);
    CHECK(end != std::string::npos);
    CHECK(adm.find("<position coordinate=\"X\">1.0000000000</position>", object) < end);
    CHECK(adm.find("<position coordinate=\"Y\">-1.0000000000</position>", object) < end);

    ex::Options options;
    options.format = ex::Format::Damf;
    CHECK(writer.open("fixed.atmos", options).ok());
    CHECK(writer.write(frame).ok() && writer.finalize().ok());
    const auto damf = read_file("fixed.atmos.metadata");
    CHECK(damf.find("ID: 10\n    samplePos: 0\n    active: true\n    pos: [1, -1, 0]") != std::string::npos);
    for (const auto* suffix : {".audio", ".metadata", ""}) {
        CHECK(fs::remove(std::string("fixed.atmos") + suffix));
    }
}

// A source with no leading LFE declaration and a non-codec frame length.
void check_binaural_tracks(ex::Format format) {
    using Mode = audio::BinauralMode;
    audio::ObjectAudioFrame frame;
    frame.object_count = 2;
    frame.frame_samples = 4200;
    frame.object_delay_samples = 7;
    frame.pcm_planar.resize(3 * frame.frame_samples, 0.5f);
    frame.pcm_planar[0] = 2.0f;  // the LFE peak must attenuate both copies equally
    auto& scene = frame.metadata.emplace();
    scene.blocks = {{0, 0}, {6, 0}, {6, 0}, {4130, 0}, {4193, 0}};
    scene.block_count = 5;
    scene.object_count = 3;
    scene.objects.resize(3);
    scene.program.bed_labels = {audio::BedChannel::kLeft, audio::BedChannel::kLfe};
    scene.objects[0].kind = scene.objects[1].kind = audio::ObjectKind::kBed;
    for (auto& object : scene.objects) { object.blocks.resize(5); }
    scene.objects[0].blocks[0].render.binaural_mode = Mode::Far;
    scene.objects[1].blocks[0].render.binaural_mode = Mode::Near;  // LFE is ignored
    auto& blocks = scene.objects[2].blocks;
    blocks[0].render.binaural_mode = Mode::Near;
    blocks[1].render.binaural_mode = Mode::Off;  // replaced at the same sample
    blocks[2].render.binaural_mode = Mode::Mid;
    blocks[3].render.binaural_mode = Mode::Near;
    blocks[3].render.qx = 32767;
    blocks[4].render = blocks[3].render;
    blocks[4].render.binaural_mode = Mode::Far;  // exactly at EOF

    ex::Options options;
    options.format = format;
    options.bed_layout = "5.1";
    const bool damf = format == ex::Format::Damf;
    const std::string path = damf ? "modes.atmos" : "modes.wav";
    ex::MasterExporter writer;
    CHECK(writer.open(path, options).ok() && writer.write(frame).ok());
    CHECK(writer.stats().tracks == 8);
    CHECK(writer.finalize().ok() && writer.stats().tracks == 9);
    const auto data = read_file(path + (damf ? ".audio" : ""));
    const auto gain = std::pow(10.0, -0.1 / 20.0) / 2.0;
    const auto quantize = [gain](float x) {
        return static_cast<unsigned>(static_cast<float>(x * gain) * 8388607.0f);
    };
    for (unsigned n = 0; n < frame.frame_samples; ++n) {
        const bool near = n < 13 || n >= 4137;
        const auto row = (damf ? 68 : 80) + 27 * n;
        CHECK(number(data, row + 9, 3, damf) == quantize(frame.plane(0)[n]));
        CHECK(number(data, row + 18, 3, damf) == quantize(0.5f));
        CHECK(number(data, row + 21, 3, damf) == (near ? quantize(0.5f) : 0));
        CHECK(number(data, row + 24, 3, damf) == (near ? 0 : quantize(0.5f)));
    }
    if (damf) {
        const auto events = read_file(path + ".metadata");
        for (const auto& [id, mode] : {std::pair{6, "far"}, {7, "near"}, {8, "undefined"}}) {
            const auto pos = events.find("  - ID: " + std::to_string(id) + "\n");
            CHECK(pos != std::string::npos);
            CHECK(events.find(std::string("binauralRenderMode: ") + mode, pos) <
                  events.find("  - ID: ", pos + 1));
        }
        CHECK(fs::remove(path + ".audio") && fs::remove(path + ".metadata"));
    } else {
        const auto seg = data.rfind(std::string("\xbd\x6f\x72\xf8", 4));
        CHECK(seg != std::string::npos);
        CHECK(data.substr(seg + 142 + 9 + 6, 3) == std::string("\x02\x01\x03", 3));
        CHECK(writer.stats().transitions == 5);  // one static track and two identical moves
    }
    CHECK(fs::remove(path));
}

void check_timing(audio::ObjectAudioFrame frame) {
    frame.metadata.emplace();
    auto& scene = *frame.metadata;
    scene.object_count = scene.block_count = 1;
    scene.blocks.resize(1);
    scene.objects.resize(1);
    scene.objects[0].blocks.resize(1);
    frame.object_delay_samples = 0;
    auto next = frame;
    next.pts_samples = 513;
    next.object_delay_samples = 49;
    next.metadata->blocks[0] = {32, 64};
    next.metadata->objects[0].blocks[0].render.qx = 32767;
    // 513 - 17 + 32 + 49 = 577, aligned to 576 (12 ms).
    for (const auto dense : {false, true}) {
        ex::Options options;
        if (dense) { options.trajectory_mode = ex::TrajectoryMode::Dense64; }
        options.adm_trim.emplace().warp_mode = 2;
        ex::MasterExporter writer;
        CHECK(writer.open("clock.wav", options).ok());
        CHECK(writer.write(frame).ok() && writer.write(next).ok());
        CHECK(writer.finalize().ok() && !writer.finalize().ok());
        const auto file = read_file("clock.wav");
        CHECK(fs::remove("clock.wav"));
        CHECK(file.find("<DolbyWarpMode>2</DolbyWarpMode>") != std::string::npos);
        CHECK(file.find("rtime=\"00:00:00.01200\"") != std::string::npos);
        CHECK((file.find("rtime=\"00:00:00.01333\"") != std::string::npos) == dense);
        CHECK(writer.stats().transitions == (dense ? 18u : 16u));
    }
    ex::Options options;
    options.format = ex::Format::Damf;
    ex::MasterExporter writer;
    CHECK(writer.open("clock", options).ok());
    CHECK(writer.write(frame).ok() && writer.write(next).ok() && writer.finalize().ok());
    const auto events = read_file("clock.atmos.metadata");
    CHECK(events.find("  - ID: 10\n    samplePos: 576\n") != std::string::npos);
    CHECK(writer.stats().transitions == 16);
    for (const auto* suffix : {".audio", ".metadata", ""}) {
        CHECK(fs::remove(std::string("clock.atmos") + suffix));
    }
}

}  // namespace

int main() try {
    const auto frame = fixture();
    check_lifecycle(frame);
    check_fixed_input_bed(frame);
    check_timing(frame);
    check_binaural_tracks(ex::Format::AdmBwf);
    check_binaural_tracks(ex::Format::Damf);
    for (const auto& [name, count] : std::array<std::pair<const char*, unsigned>, 4>{
             {{"0.1", 1}, {"5.1", 6}, {"7.1", 8}, {"7.1.2", 10}}}) {
        ex::Options options;
        options.bed_layout = name;
        if (count > 1) { check_peak_protection(options, count, frame); }
        options.format = ex::Format::Damf;
        check_peak_protection(options, count, frame);
        using Mode = ex::BinauralMode;
        for (const auto& [mode, label] : std::array<std::pair<Mode, const char*>, 4>{{
                 {Mode::Off, "off"}, {Mode::Near, "near"}, {Mode::Mid, "undefined"}, {Mode::Far, "far"}}}) {
            options.binaural_mode = mode;
            options.format = ex::Format::Damf;
            check_damf(options, count, frame, label);
            if (count > 1) {
                options.format = ex::Format::AdmBwf;
                check_adm(options, count, frame);
            }
        }
    }
    check_rollback(frame);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
