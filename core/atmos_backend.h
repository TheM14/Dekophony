#pragma once

#include "dekophony/atmos_master_exporter.h"
#include "dekophony/object_audio_abi.h"
#include "dekophony_atmos_master.h"

namespace dekophony::atmos_backend {

bool is_damf_member(const std::string& manifest, const std::string& path);
std::vector<Status> validation_errors(const atmos::Options& options);

class Exporter {
public:
    Status open(const std::string& path, const atmos::Options& options);
    Status write(const audio::ObjectAudioFrame& frame);
    Status finalize();
    void abort() { master_.reset(); }
    const atmos::Statistics& stats() const { return stats_; }

private:
    Status update_stats();
    std::unique_ptr<dekophony_atmos_master, decltype(&dekophony_atmos_master_destroy)>
        master_{nullptr, dekophony_atmos_master_destroy};
    audio::abi::FrameWriter writer_;
    atmos::Statistics stats_;
};

}  // namespace dekophony::atmos_backend
