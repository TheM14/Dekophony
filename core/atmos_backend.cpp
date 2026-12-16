#include "atmos_backend.h"

#include "foundation/module_client.h"

namespace dekophony::atmos_backend {
namespace {

Status result(std::int32_t code) {
    return module_status(code, dekophony_atmos_master_last_error);
}

dekophony_atmos_master_config config(const atmos::Options& options, dekophony_program_trim& trim) {
    dekophony_atmos_master_config cfg;
    dekophony_atmos_master_config_init(&cfg);
    cfg.format = static_cast<std::uint32_t>(options.format);
    cfg.bed_layout = options.bed_layout ? options.bed_layout->c_str() : nullptr;
    cfg.binaural_mode = static_cast<std::uint32_t>(options.binaural_mode);
    cfg.trajectory_mode = static_cast<std::uint32_t>(options.trajectory_mode);
    if (options.adm_trim) {
        audio::abi::detail::copy_trim(trim, *options.adm_trim);
        cfg.adm_trim = &trim;
    }
    return cfg;
}

}  // namespace

bool is_damf_member(const std::string& manifest, const std::string& path) {
    std::uint32_t member = 0;
    // If the check fails, do not allow a sidecar to be overwritten.
    return dekophony_atmos_master_contains_path(manifest.c_str(), path.c_str(), &member) != DEKOPHONY_OK ||
           member != 0;
}

std::vector<Status> validation_errors(const atmos::Options& options) {
    std::vector<Status> errors;
    dekophony_program_trim trim{};
    const auto cfg = config(options, trim);
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i == 0 || i < count; ++i) {
        auto status = result(dekophony_atmos_master_validate(&cfg, i, &count));
        if (!status.ok()) { errors.push_back(std::move(status)); }
    }
    return errors;
}

Status Exporter::open(const std::string& path, const atmos::Options& options) {
    dekophony_program_trim trim{};
    const auto cfg = config(options, trim);
    dekophony_atmos_master* handle = nullptr;
    auto status = result(dekophony_atmos_master_open(path.c_str(), &cfg, &handle));
    if (!status.ok()) { return status; }
    master_.reset(handle);
    return update_stats();
}

Status Exporter::write(const audio::ObjectAudioFrame& frame) {
    dekophony_object_frame input{};
    const auto code = writer_.write(frame.view(), input);
    if (code != DEKOPHONY_OK) { return Status::fail(code, "output", "invalid master input"); }
    return result(dekophony_atmos_master_write(master_.get(), &input));
}

Status Exporter::finalize() {
    auto status = result(dekophony_atmos_master_finalize(master_.get()));
    return status.ok() ? update_stats() : status;
}

Status Exporter::update_stats() {
    dekophony_atmos_master_stats stats{};
    auto status = result(dekophony_atmos_master_get_stats(master_.get(), &stats));
    if (status.ok()) {
        stats_ = {stats.bed_layout, stats.tracks, stats.samples, stats.transitions,
                  stats.input_peak, stats.attenuation_db, stats.output_peak};
    }
    return status;
}

}  // namespace dekophony::atmos_backend
