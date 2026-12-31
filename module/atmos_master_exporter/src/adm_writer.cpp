#include "adm_writer.h"
#include "foundation/fs_utf8.h"

#include <cstring>

#include "master_pcm_spool.h"

namespace dekophony::atmos {

namespace {

constexpr long kDs64BodyOffset = 20;
constexpr long kDataSizeOffset = 76;

void put_u16(std::string* out, std::uint16_t value) {
    char buffer[2];
    std::memcpy(buffer, &value, 2);
    out->append(buffer, 2);
}

void put_u32(std::string* out, std::uint32_t value) {
    char buffer[4];
    std::memcpy(buffer, &value, 4);
    out->append(buffer, 4);
}

void put_u64(std::string* out, std::uint64_t value) {
    char buffer[8];
    std::memcpy(buffer, &value, 8);
    out->append(buffer, 8);
}

}  // namespace

AdmBwfWriter::~AdmBwfWriter() { abort(); }

Status AdmBwfWriter::open(const std::string& path) {
    abort();
    finalized_ = false;
    file_ = fs_utf8::fopen(path, "wb+");
    if (file_ == nullptr) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_OPEN, stage::kOutput, "cannot open " + path);
    }
    path_ = path;
    std::string header;
    header.append("RF64", 4);
    put_u32(&header, 0xFFFFFFFFu);
    header.append("WAVE", 4);
    if (std::fwrite(header.data(), 1, header.size(), file_) != header.size()) {
        abort();
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "cannot write " + path);
    }
    const auto status = write_chunk("ds64", std::string(28, '\0'));
    if (!status.ok()) { abort(); }
    return status;
}

Status AdmBwfWriter::write_chunk(const char id[4], const std::string& body) {
    std::string header;
    header.append(id, 4);
    put_u32(&header, static_cast<std::uint32_t>(body.size()));
    if (std::fwrite(header.data(), 1, header.size(), file_) != header.size()) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "chunk header write failed");
    }
    if (!body.empty() &&
        std::fwrite(body.data(), 1, body.size(), file_) != body.size()) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "chunk body write failed");
    }
    if ((body.size() & 1u) != 0u) {
        const char pad = '\0';
        if (std::fwrite(&pad, 1, 1, file_) != 1) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "chunk padding write failed");
        }
    }
    return Status::success();
}

void AdmBwfWriter::submit_metadata(const audio::ObjectAudioFrameView& frame) {
    // A standalone caller can supply the same programme trim via the scene.
    if (frames_scanned_ < 64) {
        ++frames_scanned_;
        if (!trim_ && frame.metadata && frame.metadata->has_trim) { trim_ = frame.metadata->trim; }
    }
    // Legacy JOC masters use block zero. An object mode may first appear
    // later in the stream, so retain the full trajectory from the first
    // multi-block scene without duplicating the common single-block path.
    trajectory_.submit_frame(frame);
    const auto count = frame.metadata ? frame.metadata->block_count : 0;
    if (all_blocks_) { all_blocks_->submit_frame(frame); }
    if (count > 1 && !all_blocks_) { all_blocks_ = trajectory_; }
    for (std::size_t b = 1; b < count; ++b) { all_blocks_->submit_frame(frame, b); }
}

Status AdmBwfWriter::finalize(const Options& options, const MasterLayout& layout,
                              MasterPcmSpool& pcm_spool, Statistics& stats) {
    // Channel-dependent chunks follow ds64 once the input layout is known.
    std::string fmt;
    put_u16(&fmt, 1);
    put_u16(&fmt, static_cast<std::uint16_t>(layout.tracks()));
    put_u32(&fmt, kRate);
    put_u32(&fmt, kRate * layout.tracks() * 3u);
    put_u16(&fmt, static_cast<std::uint16_t>(layout.tracks() * 3u));
    put_u16(&fmt, 24);
    auto status = write_chunk("fmt ", fmt);
    if (!status.ok()) { return status; }
    status = write_chunk("data", std::string());
    if (!status.ok()) { return status; }
    status = pcm_spool.write_pcm24(layout, ByteOrder::Little, stats, [&](std::string_view data) {
        if (std::fwrite(data.data(), 1, data.size(), file_) != data.size()) {
            return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "audio write failed for " + path_);
        }
        return Status::success();
    });
    if (!status.ok()) { return status; }
    std::vector<adm::Track> tracks;
    const auto& trajectory = layout.has_object_modes && all_blocks_ ? *all_blocks_ : trajectory_;
    status = trajectory.build(static_cast<std::int64_t>(stats.samples), options.trajectory_mode, &tracks);
    if (!status.ok()) { return status; }

    const auto& trim = options.adm_trim ? options.adm_trim : trim_;
    const auto* program = trim ? &*trim : nullptr;
    const auto axml = adm::build_axml(tracks, static_cast<double>(stats.samples) / kRate, kRate, layout, program);
    const auto chna = adm::build_chna(layout);
    std::string dbmd;
    status = adm::build_dbmd(layout, options.binaural_mode, &dbmd, program);
    if (!status.ok()) { return status; }
    status = finish_rf64(axml, chna, dbmd, stats);
    if (status.ok()) {
        for (const auto& object : layout.objects) { stats.transitions += tracks[object.source].blocks.size(); }
    }
    return status;
}

Status AdmBwfWriter::finish_rf64(const std::string& axml, const std::string& chna,
                                 const std::string& dbmd, const Statistics& stats) {
    if (file_ == nullptr) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "ADM writer is not open");
    }
    if (finalized_) {
        return Status::fail(DEKOPHONY_ERR_STATE, stage::kOutput, "ADM writer already finalized");
    }
    // RIFF chunks are word aligned even with an odd number of tracks.
    const std::uint64_t data_len = stats.samples * stats.tracks * 3u;
    if ((data_len & 1u) && std::fputc(0, file_) == EOF) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "data padding failed");
    }
    Status status = write_chunk("axml", axml);
    if (!status.ok()) {
        return status;
    }
    status = write_chunk("chna", chna);
    if (!status.ok()) {
        return status;
    }
    status = write_chunk("dbmd", dbmd);
    if (!status.ok()) {
        return status;
    }

#ifdef _WIN32
    const auto total = _ftelli64(file_);
#else
    const auto total = ftello(file_);
#endif
    if (total < 0) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "tell failed for " + path_);
    }
    const std::uint32_t data_field =
        data_len <= 0xFFFFFFFFull ? static_cast<std::uint32_t>(data_len) : 0xFFFFFFFFu;

    if (std::fseek(file_, kDataSizeOffset, SEEK_SET) != 0) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "seek failed for " + path_);
    }
    char buffer[4];
    std::memcpy(buffer, &data_field, 4);
    if (std::fwrite(buffer, 1, 4, file_) != 4) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "data size patch failed");
    }

    std::string ds64;
    put_u64(&ds64, static_cast<std::uint64_t>(total) - 8u);
    put_u64(&ds64, data_len);
    put_u64(&ds64, stats.samples);
    put_u32(&ds64, 0);
    if (std::fseek(file_, kDs64BodyOffset, SEEK_SET) != 0) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "seek failed for " + path_);
    }
    if (std::fwrite(ds64.data(), 1, ds64.size(), file_) != ds64.size()) {
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "ds64 patch failed");
    }
    if (std::fclose(file_) != 0) {
        file_ = nullptr;
        return Status::fail(DEKOPHONY_ERR_OUTPUT_WRITE, stage::kOutput, "close failed for " + path_);
    }
    file_ = nullptr;
    finalized_ = true;
    return Status::success();
}

void AdmBwfWriter::abort() {
    if (file_ != nullptr) {
        std::fclose(file_);
        file_ = nullptr;
    }
    if (!finalized_ && !path_.empty()) {
        fs_utf8::remove(path_);
    }
    path_.clear();
}

}  // namespace dekophony::atmos
