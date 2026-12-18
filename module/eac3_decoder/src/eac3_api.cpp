#include "dekophony_eac3.h"

#include "dekophony/eac3_file_input.h"
#include "foundation/module_api.h"
#include "foundation/stages.h"

namespace decoder = dekophony::decoder;
namespace audio = dekophony::audio;

struct dekophony_eac3_decoder {
    std::unique_ptr<decoder::Decoder> impl;
    audio::CorePcmFrame storage;
};

struct dekophony_eac3_input : decoder::ElementaryFile {
    using ElementaryFile::ElementaryFile;
};

struct dekophony_eac3_scan : decoder::SyncframeFile {
    using SyncframeFile::SyncframeFile;
};

using dekophony::Status;
using dekophony::module_api::invoke;
using dekophony::module_api::invalid;

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_eac3_abi_version(void) {
    return DEKOPHONY_EAC3_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_eac3_last_error(const char** stage) {
    return dekophony::module_api::last_error(stage);
}

int32_t DEKOPHONY_CALL dekophony_eac3_create_ffmpeg(
    const char*, const char*, dekophony_eac3_decoder** out) {
    return dekophony_eac3_create_default(out);
}

int32_t DEKOPHONY_CALL dekophony_eac3_create_default(dekophony_eac3_decoder** out) {
    return invoke([&] {
        if (!out) { return invalid("missing decoder output"); }
        *out = nullptr;
        *out = new dekophony_eac3_decoder{
            decoder::make_default_decoder(), {}};
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_eac3_create_pcm(const char* path, dekophony_eac3_decoder** out) {
    return invoke([&] {
        if (!out) { return invalid("missing decoder output"); }
        *out = nullptr;
        if (!path || !*path) { return invalid("missing PCM path"); }
        *out = new dekophony_eac3_decoder{decoder::make_pcm_reader(path), {}};
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_eac3_check(const dekophony_eac3_decoder* d) {
    return invoke([&] { return d ? d->impl->check() : invalid("missing decoder"); });
}

int32_t DEKOPHONY_CALL dekophony_eac3_open(
    dekophony_eac3_decoder* d, const char* path, uint32_t layout, uint64_t count,
    double drc_scale, int32_t target_level, uint64_t limit) {
    return invoke([&] {
        if (!d || !path || !audio::channels(static_cast<audio::CoreLayout>(layout))) {
            return invalid("invalid decoder, path or core layout");
        }
        return d->impl->open({path, static_cast<audio::CoreLayout>(layout), count, drc_scale,
                              target_level, limit});
    });
}

int32_t DEKOPHONY_CALL dekophony_eac3_read(
    dekophony_eac3_decoder* d, dekophony_core_pcm_frame* frame, uint32_t* eof) {
    return invoke([&] {
        if (!d || !frame || !eof) { return invalid("invalid PCM read arguments"); }
        *frame = {};
        bool end = false;
        audio::CorePcmView view;
        auto status = d->impl->read_view(d->storage, view, end);
        *eof = end;
        if (status.ok() && !end) { *frame = audio::borrow_pcm(view); }
        return status;
    });
}

void DEKOPHONY_CALL dekophony_eac3_close(dekophony_eac3_decoder* d) {
    if (d) { d->impl->close(); }
}

void DEKOPHONY_CALL dekophony_eac3_destroy(dekophony_eac3_decoder* d) { delete d; }

int32_t DEKOPHONY_CALL dekophony_eac3_input_create(
    const char* path, const char*, const char* work_dir, dekophony_eac3_input** out) {
    return dekophony_eac3_input_create_selected(path, nullptr, work_dir, out);
}

int32_t DEKOPHONY_CALL dekophony_eac3_input_create_selected(
    const char* path, const dekophony_input_selection* selection, const char* work_dir, dekophony_eac3_input** out) {
    return invoke([&] {
        if (!out) { return invalid("missing input handle destination"); }
        *out = nullptr;
        *out = new dekophony_eac3_input(path, nullptr, work_dir, selection);
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_eac3_input_check(const dekophony_eac3_input* input) {
    return invoke([&] { return input ? input->check() : invalid("missing input"); });
}

uint32_t DEKOPHONY_CALL dekophony_eac3_input_needs_demux(const dekophony_eac3_input* input) {
    return input && input->needs_demux();
}

int32_t DEKOPHONY_CALL dekophony_eac3_input_prepare(
    dekophony_eac3_input* input, const char** path, uint64_t* frame_count) {
    return invoke([&] {
        if (!input || !path || !frame_count) { return invalid("invalid input arguments"); }
        *path = nullptr;
        *frame_count = 0;
        auto status = input->prepare();
        if (status.ok()) {
            *frame_count = input->frame_count();
            *path = input->path().c_str();
        }
        return status;
    });
}

void DEKOPHONY_CALL dekophony_eac3_input_destroy(dekophony_eac3_input* input) { delete input; }

int32_t DEKOPHONY_CALL dekophony_eac3_scan_create(const char* path, dekophony_eac3_scan** out) {
    return invoke([&] {
        if (!out) { return invalid("missing scan output"); }
        *out = nullptr;
        if (!path) { return invalid("missing scan path"); }
        auto scan = std::make_unique<dekophony_eac3_scan>(path);
        if (!scan->status().ok()) { return scan->status(); }
        *out = scan.release();
        return Status::success();
    });
}

int32_t DEKOPHONY_CALL dekophony_eac3_scan_next(
    dekophony_eac3_scan* scan, const uint8_t** data, size_t* size, uint64_t* index) {
    return invoke([&] {
        if (!scan || !data || !size || !index) { return invalid("invalid scan arguments"); }
        dekophony::eac3::Frame frame;
        const bool found = scan->next(frame);
        *data = found ? frame.data : nullptr;
        *size = found ? frame.size : 0;
        *index = found ? frame.audio_frame_index : 0;
        return scan->status();
    });
}

void DEKOPHONY_CALL dekophony_eac3_scan_destroy(dekophony_eac3_scan* scan) { delete scan; }

int32_t DEKOPHONY_CALL dekophony_eac3_syncframe_size(
    const uint8_t* data, size_t size, size_t offset, size_t* frame_bytes) {
    return invoke([&] {
        if (!data || !frame_bytes) { return invalid("missing syncframe data or size output"); }
        const auto code = dekophony::eac3::FrameReader::frame_bytes(data, size, offset, frame_bytes);
        if (code == DEKOPHONY_OK) { return Status::success(); }
        return Status::fail(code, dekophony::stage::kEac3, "invalid or truncated E-AC-3 syncframe at byte " +
                                               std::to_string(offset));
    });
}

}  // extern "C"
