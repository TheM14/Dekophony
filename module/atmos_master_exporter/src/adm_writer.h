#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "foundation/stages.h"
#include "adm_tracks.h"
#include "dekophony/object_audio.h"

namespace dekophony::atmos {

class MasterPcmSpool;

class AdmBwfWriter {
public:
    static constexpr std::uint32_t kRate = 48000;

    AdmBwfWriter() = default;
    ~AdmBwfWriter();

    AdmBwfWriter(const AdmBwfWriter&) = delete;
    AdmBwfWriter& operator=(const AdmBwfWriter&) = delete;

    Status open(const std::string& path);

    void submit_metadata(const audio::ObjectAudioFrameView& frame);

    Status finalize(const Options& options, const MasterLayout& layout, MasterPcmSpool& pcm_spool,
                    Statistics& stats);

private:
    void abort();
    Status finish_rf64(const std::string& axml, const std::string& chna, const std::string& dbmd,
                       const Statistics& stats);
    Status write_chunk(const char id[4], const std::string& body);

    std::FILE* file_ = nullptr;
    std::string path_;
    adm::TrajectoryBuilder trajectory_;
    std::optional<adm::TrajectoryBuilder> all_blocks_;
    std::optional<audio::ProgramTrim> trim_;
    std::uint32_t frames_scanned_ = 0;
    bool finalized_ = false;
};

}  // namespace dekophony::atmos
