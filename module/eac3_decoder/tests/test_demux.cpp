#include "dekophony/eac3_demux.h"
#include "dekophony/eac3_file_input.h"
#include "dekophony/eac3_raw.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>

using namespace dekophony::eac3;
using namespace dekophony::eac3::demux;
using dekophony::Status;
using Data = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " #x);                              \
    } while (0)

namespace {

Data load(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    CHECK(f);
    return Data(std::istreambuf_iterator<char>(f), {});
}
Data join(std::initializer_list<Data> parts) {
    Data b;
    for (const auto& part : parts) b.insert(b.end(), part.begin(), part.end());
    return b;
}
Data word(std::uint64_t n, unsigned width = 4) {
    Data b(width);
    for (auto i = width; i; --i) {
        b[i - 1] = static_cast<std::uint8_t>(n);
        n >>= 8;
    }
    return b;
}
Data text(std::string s) {
    return Data(s.begin(), s.end());
}

// Header and CRC only, for transport tests. The external vectors exercise DSP.
const Data frame{0x0b, 0x77, 0, 5, 0x34, 0x80, 0, 0, 0, 0, 0x59, 0x66};

struct Capture {
    Report report;
    Data bytes;
    std::vector<Packet> packets;
    Sink sink() {
        return [this](Packet&& p) {
            CHECK(p.sequence == packets.size() && p.es_offset == bytes.size() && !p.damaged);
            CHECK(p.sequence || p.config);
            bytes.insert(bytes.end(), p.payload.begin(), p.payload.end());
            packets.push_back(std::move(p));
            return Status::success();
        };
    }
    void read(const Data& input, const Options& opts = {}) {
        auto s = read_memory(input, opts, report, sink());
        if (!s.ok()) throw std::runtime_error(s.message());
    }
};
void reject(const Data& b, const Options& opts = {}) {
    Report r;
    CHECK(!read_memory(b, opts, r, {}).ok());
}

Data box(const char* type, const Data& payload) {
    return join({word(payload.size() + 8), text(type), payload});
}

Data timing(std::initializer_list<std::pair<unsigned, std::int64_t>> runs, unsigned version = 0) {
    auto table = join({word(version << 24), word(runs.size())});
    for (auto [n, value] : runs)
        table = join({table, word(n), word(static_cast<std::uint32_t>(value))});
    return table;
}

// Two samples in a single co64 chunk, compact 4-bit stz2, signed ctts,
// leading free, large mdat and a trailing moov.
Data mp4_file(unsigned pos = 24, bool alternate = false, const Data& stts = timing({{2, 1536}}),
              const Data& ctts = timing({{2, -16}}, 1)) {
    auto media = join({box("free", {}), word(1), text("mdat"), word(16 + 2 * frame.size(), 8), frame, frame});
    auto entry = box("ec-3", join({Data(6), {0, 1}, Data(20), box("dec3", {6, 0, 0x20, 4, 0})}));
    auto stbl =
        box("stbl", join({box("stsd", join({word(0), word(1), entry})),
                          box("stz2", join({word(0), word(4), word(2), {0xcc}})),
                          box("stsc", join({word(0), word(1), word(1), word(2), word(1)})),
                          box("stts", stts), box("ctts", ctts),
                          box("co64", join({word(0), word(1), word(pos, 8)}))}));
    auto refs = box("dinf", box("dref", join({word(0), word(1), box("url ", word(1))})));
    auto mdia = [&](unsigned language) {
        return box("mdia",
                   join({box("mdhd", join({Data(12), word(48000), word(0), word(language, 2), Data(2)})),
                         box("hdlr", join({Data(8), text("soun")})), box("minf", join({refs, stbl}))}));
    };
    auto tkhd = box("tkhd", join({word(1), Data(8), word(18)}));
    auto edits = box("edts", box("elst", join({word(0), word(2), word(4), word(0xffffffff), word(65536),
                                               word(64), word(128), word(65536)})));
    auto mvhd = box("mvhd", join({Data(12), word(1000)}));
    auto main = box("trak", join({tkhd, edits, mdia(0x15c7)}));                                      // eng
    auto other = box("trak", join({box("tkhd", join({word(2), Data(8), word(29)})), mdia(0x2a0e)})); // jpn
    return join({media, box("moov", join({mvhd, main, alternate ? other : Data{}}))});
}

Data element(Data id, Data body) {
    CHECK(body.size() < 16383);
    return join({id, word(0x4000 + body.size(), 2), body});
}
Data matroska_file(unsigned algo = 3) {
    auto header = element({0x1a, 0x45, 0xdf, 0xa3}, element({0x42, 0x82}, text("matroska")));
    auto compression =
        element({0x50, 0x34}, join({element({0x42, 0x54}, word(algo, 1)), element({0x42, 0x55}, {11, 119})}));
    auto encodings = element({0x6d, 0x80}, element({0x62, 0x40}, compression));
    auto track =
        element({0xae}, join({element({0xd7}, {7}), element({0x83}, {2}), element({0x86}, text("A_EAC3")),
                              element({0x56, 0xaa}, {4}), encodings}));
    auto tracks = element({0x16, 0x54, 0xae, 0x6b}, track);
    Data body(frame.begin() + 2, frame.end());
    auto block = element({0xa1}, join({{0x87, 0xff, 0xff, 4, 1}, body, body}));
    auto group = element({0xa0}, join({block, element({0x9b}, {64}), element({0x75, 0xa2}, {0xfc})}));
    Data cluster{0x1f, 0x43, 0xb6, 0x75, 0xff};
    return join({header,
                 {0x18, 0x53, 0x80, 0x67, 0xff},
                 tracks,
                 cluster,
                 element({0xe7}, {1}),
                 group,
                 cluster,
                 element({0xe7}, {65}),
                 element({0xa3}, join({{0x87, 0xff, 0xff, 0}, body}))});
}

Data packet(unsigned pid, unsigned counter, bool start, Data bytes) {
    CHECK(bytes.size() <= 182);
    auto header = join({{0x47},
                        word(pid + (start ? 0x4000 : 0), 2),
                        word(0x30 + counter, 1),
                        word(183 - bytes.size(), 1),
                        {0}});
    header.resize(188 - bytes.size(), 255);
    return join({header, bytes});
}
Data section(Data b) {
    std::uint32_t r = 0xffffffff;
    for (auto byte : b) {
        r ^= std::uint32_t(byte) << 24;
        for (int i = 0; i < 8; ++i) r = (r << 1) ^ ((r & 0x80000000) ? 0x04c11db7 : 0);
    }
    return join({b, word(r)});
}
Data pes(Data b, std::uint64_t tick) {
    auto pts =
        join({word(0x21 | ((tick >> 29) & 14), 1), word((tick >> 14) | 1, 2), word((tick << 1) | 1, 2)});
    return join({{0, 0, 1, 0xbd}, word(b.size() + 8, 2), {0x80, 0x80, 5}, pts, b});
}
Data ts_file() {
    auto pat = section({0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 3, 0xf0, 0});
    auto pmt = section({2, 0xb0, 18, 0, 3, 0xc1, 0, 0, 0xe1, 0, 0xf0, 0, 0x87, 0xe1, 0, 0xf0, 0});
    auto first = pes(Data(frame.begin(), frame.begin() + 5), (1ull << 33) - 2880);
    auto second = pes(join({Data(frame.begin() + 5, frame.end()), frame}), 0);
    auto piece = packet(256, 15, true, Data(first.begin(), first.begin() + 3));
    // PSI pointer completes a section. PES header and syncframe cross separate
    // boundaries. The duplicate payload and adaptation-only packet add no bytes.
    auto adaptation = Data(188, 0);
    adaptation[0] = 0x47;
    adaptation[1] = 1;
    adaptation[3] = 0x2f;
    adaptation[4] = 183;
    return join({{0x12, 0x34},
                 packet(0, 0, true, join({{0}, pat})),
                 packet(4096, 0, true, join({{0}, Data(pmt.begin(), pmt.end() - 4)})),
                 packet(4096, 1, true, join({{4}, Data(pmt.end() - 4, pmt.end()), {255}})),
                 piece,
                 piece,
                 adaptation,
                 packet(256, 0, false, Data(first.begin() + 3, first.end())),
                 packet(256, 1, true, second)});
}

void eb3_cases() {
    Data stamp(16);
    stamp[0] = 1;
    stamp[1] = 16;
    auto later = stamp;
    later[9] = 1;
    // CRC-valid AC-3 core and two different dependent lengths. Include the
    // timecode signature inside the payload so scanning for it would fail.
    Data core{0x0b, 0x77, 0x8d, 0x4b, 0, 0x30, 0xe1};
    core.resize(128);
    const Data dep{0x0b, 0x77, 0x40, 5, 0x34, 0x80, 0, 1, 16, 0, 0xb8, 0xe9};
    Data longer(dep.begin(), dep.end() - 2);
    longer[3] = 11;
    longer.resize(22);
    longer.insert(longer.end(), {0x89, 0x89});
    const auto first = join({stamp, core, dep});
    const auto input = join({first, later, core, longer});
    Capture c;
    c.read(input);
    CHECK(c.report.format == Format::Eb3 && c.packets.size() == 2);
    CHECK(c.report.audio_frames == 2 && c.report.samples == 3072 && c.report.sample_rate == 48000);
    CHECK(c.bytes == join({core, dep, core, longer}));
    CHECK(c.packets[0].source.size() == 1 && c.packets[0].source[0].offset == 16 &&
          c.packets[0].source[0].length == core.size() + dep.size());
    CHECK(c.packets[1].source.size() == 1 && c.packets[1].source[0].offset == first.size() + 16 &&
          c.packets[1].source[0].length == core.size() + longer.size());
    Capture short_reads;
    auto read_byte = [&](std::uint64_t pos, std::span<std::uint8_t> out) {
        out[0] = input.at(pos);
        return 1;
    };
    CHECK(read_at(input.size(), read_byte, {}, short_reads.report, short_reads.sink()).ok());
    CHECK(short_reads.bytes == c.bytes);
    reject(join({stamp, dep}));
    reject(join({first, core, dep}));
    reject(join({first, later, core}));
    reject(join({first, later}));
    auto damaged = input;
    damaged[first.size() + 1] = 15;
    reject(damaged);
    damaged = input;
    damaged.pop_back();
    reject(damaged);
}

void core_cases() {
    eb3_cases();
    auto mp4 = mp4_file();
    Capture m;
    m.read(mp4);
    CHECK(m.bytes == join({frame, frame}) && m.report.samples == 3072);
    CHECK(m.packets[0].track == 18 && m.packets[0].pts == 48 && m.packets[1].dts == 1600);
    CHECK(m.packets[1].source[0].offset == 36);
    reject(mp4_file(16));
    // A remuxed M4A can have an all-zero ctts covering only a prefix of the
    // samples. Its edit offset and final shortened duration still apply.
    auto with_ctts = [](const Data& table) {
        return mp4_file(24, false, timing({{1, 1536}, {1, 896}}), table);
    };
    Capture short_ctts;
    short_ctts.read(with_ctts(timing({{1, 0}})));
    CHECK(short_ctts.bytes == m.bytes && short_ctts.report.samples == 3072);
    CHECK(short_ctts.packets[0].pts == 64 && short_ctts.packets[1].pts == 1600);
    CHECK(short_ctts.packets[1].duration == 896);
    // Apply only offsets for actual samples. Preserve a nonzero prefix, skip
    // zero-count runs and ignore trailing offsets without inventing packets.
    Capture prefix;
    prefix.read(with_ctts(timing({{1, 8}})));
    CHECK(prefix.packets[0].pts == 72 && prefix.packets[1].pts == 1600);
    Capture signed_prefix;
    signed_prefix.read(with_ctts(timing({{1, -16}}, 1)));
    CHECK(signed_prefix.packets[0].pts == 48 && signed_prefix.packets[1].pts == 1600);
    Capture excess;
    excess.read(with_ctts(timing({{0, 42}, {3, 8}, {1, 12}})));
    CHECK(excess.packets.size() == 2 && excess.bytes == m.bytes);
    CHECK(excess.packets[0].pts == 72 && excess.packets[1].pts == 1608);
    reject(with_ctts(join({word(0), word(1), word(1)}))); // truncated entry
    // Unlike ctts, decode durations must cover exactly the two samples.
    reject(mp4_file(24, false, timing({{1, 1536}})));
    reject(mp4_file(24, false, timing({{3, 1536}})));
    reject(mp4_file(24, false, timing({{0, 1536}, {2, 1536}})));
    Capture padded;
    padded.read(mp4_file(24, false, timing({{1, 1536}, {1, 576}})));
    CHECK(padded.packets.back().duration == 576 && padded.report.samples == 3072);
    reject(mp4_file(24, false, timing({{1, 576}, {1, 1536}})));
    auto multilingual = mp4_file(24, true);
    Options chosen;
    chosen.language = "jpn";
    Capture preferred;
    preferred.read(multilingual, chosen);
    CHECK(preferred.packets.front().track == 29);
    chosen.track = 18;
    Capture explicit_track;
    explicit_track.read(multilingual, chosen);
    CHECK(explicit_track.packets.front().track == 18);
    auto mkv = matroska_file();
    Capture k;
    k.read(mkv);
    CHECK(k.bytes == join({frame, frame, frame}) && k.packets.size() == 3);
    CHECK(k.packets[0].block_duration_ns == 64000000 && !k.packets[1].block_duration_ns);
    CHECK(k.packets[0].lace_count == 2 && k.packets[1].lace_index == 1);
    CHECK(k.packets[0].pts == -4 && k.packets[0].discard_padding_ns == -4 && k.packets[2].pts == 63999996);
    reject(matroska_file(0));
    auto ts = ts_file();
    Capture t;
    t.read(ts);
    CHECK(t.bytes == m.bytes && t.packets.size() == 2 && t.packets[1].pts == (1ll << 33));
    CHECK(t.packets[0].program == 3 && t.packets[0].track == 256);
    auto broken = ts;
    broken[2 + 187] ^= 1; // PAT CRC
    reject(broken);
    broken = ts;
    broken[2 + 188 * 6 + 3] ^= 1; // continuity loss
    reject(broken);
    broken = ts;
    broken[2 + 188 * 7 + 3] |= 0x80; // scrambling
    reject(broken);
    for (const auto& bytes : {frame, mp4, mkv, ts}) {
        auto truncated = bytes;
        truncated.pop_back();
        reject(truncated);
        Options o;
        o.track = 12345;
        reject(bytes, o);
        Report r;
        auto status = read_memory(
            bytes, {}, r, [](Packet&&) { return Status::fail(DEKOPHONY_ERR_CANCELLED, "test", "stop"); });
        CHECK(status.code() == DEKOPHONY_ERR_CANCELLED && r.packets == 1);
        CHECK(read_at(bytes.size(), [](auto, auto) { return 0; }, {}, r, {}).code() == DEKOPHONY_ERR_IO);
    }
    auto swapped = frame;
    for (std::size_t i = 0; i < swapped.size(); i += 2) std::swap(swapped[i], swapped[i + 1]);
    Capture raw;
    raw.read(swapped);
    CHECK(raw.report.swapped && raw.bytes == frame);
    reject(Data(128, 0));
    reject(join({{11, 119, 0, 0, 0, 0x40}, Data(122)})); // pure AC-3
}

std::vector<double> decode(const Data& data) {
    RawDecoder d;
    d.push(data);
    d.finish();
    std::vector<double> pcm;
    RawPcm frame_pcm;
    for (;;) {
        auto result = d.next(frame_pcm);
        if (result == RawDecoder::Result::End) break;
        CHECK(result == RawDecoder::Result::Frame && !frame_pcm.concealed);
        pcm.insert(pcm.end(), frame_pcm.interleaved.begin(), frame_pcm.interleaved.end());
    }
    return pcm;
}

void vectors(const fs::path& root) {
    const auto es = load(root / "reference.eac3");
    auto pcm = decode(es);
    CHECK(pcm.size() == 2 * 12288 && es.size() == 6144);
    for (auto name : {"reference.eac3", "interleaved.mp4", "fragmented.mp4", "interleaved.mkv", "lacing.mka",
                      "atsc.ts", "dvb.ts", "disc.m2ts", "stride204.ts", "media.m4s"}) {
        const auto path = root / name;
        std::cout << name << std::endl;
        auto data = load(path);
        Options options;
        Data init;
        if (path.extension() == ".m4s") {
            Report r;
            CHECK(!read_memory(data, {}, r, {}).ok() && r.needs_init);
            init = load(root / "init.mp4");
            options.initialization = init;
        }
        Capture file;
        auto status = read_file(path.string(), options, file.report, file.sink());
        if (!status.ok()) throw std::runtime_error(status.message());
        CHECK(file.bytes == es && decode(file.bytes) == pcm && file.report.audio_frames == 8 &&
              file.report.samples == 12288);
        Capture chunked;
        auto source = [&](std::uint64_t pos, std::span<std::uint8_t> out) {
            auto n = std::min<std::size_t>(1 + pos % 7, out.size());
            std::copy_n(data.data() + pos, n, out.data());
            return n;
        };
        CHECK(read_at(data.size(), source, options, chunked.report, chunked.sink()).ok());
        CHECK(chunked.bytes == es && chunked.packets.size() == file.packets.size());
        for (auto& p : file.packets) {
            Data original;
            for (auto r : p.source) {
                CHECK(r.offset + r.length <= data.size());
                original.insert(original.end(), data.begin() + r.offset, data.begin() + r.offset + r.length);
            }
            CHECK(original == p.payload);
            auto index = static_cast<std::int64_t>(p.es_offset / 768);
            if (file.report.format == Format::Mp4) {
                CHECK(p.track == 2 && p.ticks_per_second == 48000 && p.dts == 1536 * index &&
                      p.duration == 1536);
            } else if (file.report.format == Format::Matroska) {
                CHECK(p.track == (path.extension() == ".mka" ? 1u : 2u));
                CHECK(p.ticks_per_second == 1000000000 && p.pts == 32000000 * index);
            } else if (file.report.format == Format::TransportStream) {
                CHECK(p.track == (path.extension() == ".m2ts" ? 0x1101u : 0x101u));
                CHECK(p.program == 1 && p.ticks_per_second == 90000 && p.pts == 126000 + 2880 * index);
                CHECK(p.source.size() > 1);
            }
        }
        if (file.report.tracks.size() > 1) {
            options.track = file.report.tracks[0].id;
            reject(data, options);
        }
        if (init.empty()) {
            std::string prepared;
            {
                dekophony::decoder::ElementaryFile input(path.string().c_str());
                CHECK(input.check().ok() && input.prepare().ok() && input.frame_count() == 8);
                prepared = input.path();
                CHECK(load(prepared) == es && input.prepare().ok() && input.path() == prepared);
            }
            CHECK(fs::exists(prepared) == (file.report.format == Format::Elementary));
        }
    }
    reject(load(root / "aac-only.m4a"));
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2) vectors(argv[1]);
        else core_cases();
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
