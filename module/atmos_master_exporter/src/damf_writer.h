#pragma once

#include <filesystem>
#include <fstream>

#include "damf_metadata.h"
#include "foundation/stages.h"

namespace dekophony::atmos {

class MasterPcmSpool;

// One instance per master. The manifest is published last, after both sidecars.
class DamfWriter {
public:
    ~DamfWriter();
    Status open(const std::string& path, const BedLayout& bed);
    void submit_metadata(const audio::ObjectAudioFrameView& frame) { metadata_.submit(frame); }
    Status finalize(const Options& options, MasterPcmSpool& pcm_spool, Statistics& stats);

private:
    Status publish();
    std::filesystem::path path_;
    std::filesystem::path staging_;
    BedLayout bed_{};
    std::ofstream audio_;
    DamfMetadata metadata_;
};

}  // namespace dekophony::atmos
