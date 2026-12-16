#include "dekophony_atmos_master.h"
#include "dekophony/atmos_master_exporter.h"
#include "dekophony/object_audio_abi.h"
#include "foundation/module_api.h"

struct dekophony_atmos_master {
    dekophony::atmos::MasterExporter impl;
    dekophony::audio::abi::FrameReader reader;
};

namespace {

dekophony::Status options(const dekophony_atmos_master_config* config, dekophony::atmos::Options& out) {
    using namespace dekophony;
    if (!config || config->struct_size != sizeof(*config)) { return module_api::invalid("invalid master config"); }
    if (config->abi_version != DEKOPHONY_ATMOS_MASTER_ABI_VERSION) {
        return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "output", "unsupported master ABI");
    }
    out.format = static_cast<atmos::Format>(config->format);
    if (config->bed_layout) { out.bed_layout = config->bed_layout; }
    out.binaural_mode = static_cast<atmos::BinauralMode>(config->binaural_mode);
    out.trajectory_mode = static_cast<atmos::TrajectoryMode>(config->trajectory_mode);
    if (config->adm_trim) { audio::abi::detail::copy_trim(out.adm_trim.emplace(), *config->adm_trim); }
    return Status::success();
}

}  // namespace

using dekophony::Status;
using dekophony::module_api::invoke;
using dekophony::module_api::invalid;

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_atmos_master_abi_version(void) {
    return DEKOPHONY_ATMOS_MASTER_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_atmos_master_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_validate(
    const dekophony_atmos_master_config* config, uint32_t index, uint32_t* issue_count) {
    return invoke([&] {
        if (!issue_count) { return invalid("missing issue count"); }
        *issue_count = 0;
        dekophony::atmos::Options opts;
        auto status = options(config, opts);
        if (!status.ok()) { return status; }
        const auto issues = dekophony::atmos::validation_errors(opts);
        *issue_count = static_cast<uint32_t>(issues.size());
        return index < issues.size() ? issues[index] : Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_contains_path(
    const char* manifest, const char* path, uint32_t* member) {
    return invoke([&] {
        if (!manifest || !path || !member) { return invalid("missing DAMF path"); }
        *member = dekophony::atmos::is_damf_member(manifest, path);
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_open(
    const char* path, const dekophony_atmos_master_config* config, dekophony_atmos_master** out) {
    return invoke([&] {
        if (!path || !out) { return invalid("missing output path or master"); }
        *out = nullptr;
        dekophony::atmos::Options opts;
        auto status = options(config, opts);
        if (!status.ok()) { return status; }
        auto master = std::make_unique<dekophony_atmos_master>();
        status = master->impl.open(path, opts);
        if (status.ok()) { *out = master.release(); }
        return status;
    });
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_write(
    dekophony_atmos_master* master, const dekophony_object_frame* frame) {
    return invoke([&] {
        if (!master) { return invalid("missing master"); }
        dekophony::audio::ObjectAudioFrameView view;
        const auto code = master->reader.read(frame, view);
        if (code != DEKOPHONY_OK) { return Status::fail(code, "output", "invalid master input"); }
        return master->impl.write_view(view);
    });
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_finalize(dekophony_atmos_master* master) {
    return invoke([&] { return master ? master->impl.finalize() : invalid("missing master"); });
}

int32_t DEKOPHONY_CALL dekophony_atmos_master_get_stats(
    const dekophony_atmos_master* master, dekophony_atmos_master_stats* out) {
    return invoke([&] {
        if (!master || !out) { return invalid("missing master or statistics"); }
        const auto& s = master->impl.stats();
        *out = {s.bed_layout.c_str(), s.tracks, s.samples, s.transitions,
                s.input_peak, s.attenuation_db, s.output_peak};
        return Status::success();
    });
}

void DEKOPHONY_CALL dekophony_atmos_master_destroy(dekophony_atmos_master* master) {
    delete master;
}

}  // extern "C"
