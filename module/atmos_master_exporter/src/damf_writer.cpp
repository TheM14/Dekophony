#include "damf_writer.h"

#include <bit>
#include <cwchar>
#include <system_error>

#include "master_pcm_spool.h"
#include "foundation/fs_utf8.h"

namespace dekophony::atmos {
namespace fs = std::filesystem;
namespace {

constexpr const char* kSuffixes[] = {".audio", ".metadata", ""};

void put_be(std::ostream& out, std::uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) {
        out.put(static_cast<char>((value >> (8 * i)) & 0xffu));
    }
}

// CAF v1, packed signed big-endian LPCM. The data chunk includes editCount.
void write_header(std::ostream& out, std::uint32_t tracks, std::uint64_t samples) {
    out << "caff";
    put_be(out, 1, 2);
    put_be(out, 0, 2);
    out << "desc";
    put_be(out, 32, 8);
    put_be(out, std::bit_cast<std::uint64_t>(48000.0), 8);
    out << "lpcm";
    put_be(out, 0, 4);
    put_be(out, tracks * 3, 4);
    put_be(out, 1, 4);
    put_be(out, tracks, 4);
    put_be(out, 24, 4);
    out << "data";
    put_be(out, 4 + samples * tracks * 3, 8);
    put_be(out, 0, 4);
}

Status write_error(const fs::path& path) {
    return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput,
                        "cannot write DAMF file " + fs_utf8::from_path(path));
}

}  // namespace

std::string damf_manifest_path(const std::string& path) {
    return path.ends_with(".atmos") ? path : path + ".atmos";
}

bool is_damf_member(const std::string& manifest, const std::string& path) {
    if (path.empty()) { return false; }
    std::error_code ec;
    const auto candidate = fs::absolute(fs_utf8::to_path(path), ec).lexically_normal();
    if (ec) { return false; }
    for (const auto* suffix : kSuffixes) {
        const auto member = fs::absolute(fs_utf8::to_path(manifest + suffix), ec).lexically_normal();
        if (ec) { continue; }
#ifdef _WIN32
        if (_wcsicmp(candidate.c_str(), member.c_str()) == 0) { return true; }
#else
        if (candidate == member) { return true; }
#endif
        if (fs::equivalent(candidate, member, ec)) { return true; }
    }
    return false;
}

DamfWriter::~DamfWriter() {
    if (audio_.is_open()) { audio_.close(); }
    if (staging_.empty()) { return; }
    std::error_code ec;
    for (const auto* suffix : kSuffixes) {
        fs::remove(staging_ / (std::string("new") + suffix), ec);
    }
    // A backup that could not be restored must survive an I/O failure.
    fs::remove(staging_, ec);
}

Status DamfWriter::open(const std::string& path, const BedLayout& bed) {
    if (!staging_.empty()) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "DAMF writer already used");
    }
    path_ = fs_utf8::to_path(path);
    bed_ = bed;
    std::error_code ec;
    const auto dir = fs_utf8::to_path(path + ".writing");
    if (!fs::create_directory(dir, ec)) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput,
                            "cannot create DAMF staging directory " + path + ".writing");
    }
    staging_ = dir;
    audio_.open(staging_ / "new.audio", std::ios::binary);
    if (!audio_) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput, "cannot open " + path + ".audio");
    }
    return Status::success();
}

Status DamfWriter::finalize(const Options& options, MasterPcmSpool& pcm_spool, Statistics& stats) {
    write_header(audio_, bed_.tracks(), stats.samples);
    const auto status = pcm_spool.write_pcm24(bed_, ByteOrder::Big, stats, [&](std::string_view data) {
        audio_.write(data.data(), static_cast<std::streamsize>(data.size()));
        return audio_ ? Status::success() : write_error(path_);
    });
    if (!status.ok()) { return status; }
    audio_.close();
    if (!audio_) { return write_error(path_); }

    std::ofstream metadata(staging_ / "new.metadata", std::ios::binary);
    stats.transitions = metadata_.write(metadata, bed_, static_cast<std::int64_t>(stats.samples),
                                        options.binaural_mode);
    metadata.close();
    if (!metadata) { return write_error(staging_ / "new.metadata"); }
    std::ofstream manifest(staging_ / "new", std::ios::binary);
    write_damf_manifest(manifest, fs_utf8::from_path(path_.filename()), bed_);
    manifest.close();
    if (!manifest) { return write_error(staging_ / "new"); }
    return publish();
}

Status DamfWriter::publish() {
    // Keep the previous set until all three renames succeed. No cross-volume
    // moves and no partial new master on an ordinary write/rename failure.
    std::error_code ec;
    const auto base = fs_utf8::from_path(path_);
    auto dest = [&](std::size_t i) { return fs_utf8::to_path(base + kSuffixes[i]); };
    auto backup = [&](std::size_t i) { return staging_ / (std::string("old") + kSuffixes[i]); };
    bool saved[3] = {};
    std::size_t installed = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        if (fs::exists(dest(i), ec)) {
            if (!fs::is_regular_file(dest(i), ec)) {
                ec = std::make_error_code(std::errc::invalid_argument);
                break;
            }
            fs::rename(dest(i), backup(i), ec);
            saved[i] = !ec;
        }
        if (ec) { break; }
    }
    while (!ec && installed < 3) {
        fs::rename(staging_ / (std::string("new") + kSuffixes[installed]), dest(installed), ec);
        if (!ec) { ++installed; }
    }
    if (ec) {
        const std::string reason = ec.message();
        while (installed) { fs::remove(dest(--installed), ec); }
        for (std::size_t i = 0; i < 3; ++i) {
            if (saved[i]) { fs::rename(backup(i), dest(i), ec); }
        }
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput,
                            "cannot publish DAMF " + base + ": " + reason);
    }
    for (std::size_t i = 0; i < 3; ++i) {
        if (saved[i]) { fs::remove(backup(i), ec); }
    }
    return Status::success();
}

}  // namespace dekophony::atmos
