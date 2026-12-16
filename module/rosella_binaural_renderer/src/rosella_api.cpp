#include "dekophony_rosella.h"

#include <memory>
#include <new>
#include <string>
#include <vector>

#include "dekophony/object_audio_abi.h"
#include "dekophony/rosella_binaural.h"

struct dekophony_rosella_renderer {
    std::unique_ptr<dekophony::binaural::Renderer> impl;
    dekophony::audio::abi::FrameReader reader;
    std::string summary;
};

// Output buffers have independent lifetimes. The DSP swaps its result into
// the selected buffer, so the next render can overlap a file write.
struct dekophony_rosella_pcm {
    std::vector<double> samples;
};

namespace {

using dekophony::Status;

struct Diagnostic {
    std::string stage;
    std::string message;
    const char* exception = nullptr;
};
thread_local Diagnostic diagnostic;

template<class F>
int32_t invoke(F operation) noexcept {
    diagnostic.exception = nullptr;
    diagnostic.stage.clear();
    diagnostic.message.clear();
    try {
        const auto status = operation();
        if (!status.ok()) {
            diagnostic.stage = status.stage();
            diagnostic.message = status.message();
        }
        return status.code();
    } catch (const std::bad_alloc&) {
        diagnostic.exception = "Rosella allocation failed";
        return DEKOPHONY_ERR_OUT_OF_MEMORY;
    } catch (...) {
        diagnostic.exception = "unexpected exception in Rosella";
        return DEKOPHONY_ERR_INTERNAL;
    }
}

Status invalid_argument() {
    return Status::fail(DEKOPHONY_ERR_INVALID_ARGUMENT, "render", "invalid Rosella argument");
}

}  // namespace

extern "C" {

uint32_t DEKOPHONY_CALL dekophony_rosella_abi_version(void) {
    return DEKOPHONY_ROSELLA_ABI_VERSION;
}

const char* DEKOPHONY_CALL dekophony_rosella_last_error(const char** stage) {
    if (stage) { *stage = diagnostic.exception ? "render" : diagnostic.stage.c_str(); }
    return diagnostic.exception ? diagnostic.exception : diagnostic.message.c_str();
}

int32_t DEKOPHONY_CALL dekophony_rosella_create(const dekophony_rosella_config* config,
                                               dekophony_rosella_renderer** renderer) {
    return invoke([&] {
        if (!renderer) { return invalid_argument(); }
        *renderer = nullptr;
        if (!config || config->struct_size != sizeof(*config)) { return invalid_argument(); }
        if (config->abi_version != DEKOPHONY_ROSELLA_ABI_VERSION) {
            return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, "render", "unsupported Rosella ABI");
        }
        dekophony::rosella::Options options;
        if (config->model_path) { options.model_path = config->model_path; }
        options.profile = static_cast<dekophony::rosella::Profile>(config->profile);
        options.filterbank = static_cast<dekophony::rosella::Filterbank>(config->filterbank);
        options.tail_seconds = config->tail_seconds;
        auto result = std::make_unique<dekophony_rosella_renderer>();
        auto status = dekophony::rosella::create(options, result->impl, &result->summary);
        if (status.ok()) { *renderer = result.release(); }
        return status;
    });
}

void DEKOPHONY_CALL dekophony_rosella_destroy(dekophony_rosella_renderer* renderer) {
    delete renderer;
}

const char* DEKOPHONY_CALL dekophony_rosella_model_summary(const dekophony_rosella_renderer* renderer) {
    return renderer ? renderer->summary.c_str() : nullptr;
}

dekophony_rosella_pcm* DEKOPHONY_CALL dekophony_rosella_pcm_create(void) {
    return new (std::nothrow) dekophony_rosella_pcm();
}

void DEKOPHONY_CALL dekophony_rosella_pcm_destroy(dekophony_rosella_pcm* pcm) {
    delete pcm;
}

const double* DEKOPHONY_CALL dekophony_rosella_pcm_data(const dekophony_rosella_pcm* pcm,
                                                        uint64_t* sample_count) {
    if (sample_count) { *sample_count = pcm ? pcm->samples.size() / 2 : 0; }
    return pcm && !pcm->samples.empty() ? pcm->samples.data() : nullptr;
}

int32_t DEKOPHONY_CALL dekophony_rosella_render(dekophony_rosella_renderer* renderer,
                                               const dekophony_object_frame* frame,
                                               dekophony_rosella_pcm* output) {
    return invoke([&] {
        if (!renderer || !output) { return invalid_argument(); }
        dekophony::audio::ObjectAudioFrameView view;
        const auto code = renderer->reader.read(frame, view);
        if (code != DEKOPHONY_OK) {
            return Status::fail(code, "render", "invalid or unsupported Rosella object frame");
        }
        return renderer->impl->render_view(view, output->samples);
    });
}

int32_t DEKOPHONY_CALL dekophony_rosella_finish(dekophony_rosella_renderer* renderer,
                                               dekophony_rosella_pcm* output) {
    return invoke([&] {
        if (!renderer || !output) { return invalid_argument(); }
        return renderer->impl->finish(output->samples);
    });
}

int32_t DEKOPHONY_CALL dekophony_rosella_reset(dekophony_rosella_renderer* renderer) {
    return invoke([&] { return renderer ? renderer->impl->reset() : invalid_argument(); });
}

int32_t DEKOPHONY_CALL dekophony_rosella_get_stats(const dekophony_rosella_renderer* renderer,
                                                  dekophony_rosella_stats* stats) {
    return invoke([&] {
        if (!renderer || !stats) { return invalid_argument(); }
        const auto values = renderer->impl->stats();
        *stats = {values.input_samples, values.metadata_updates, values.transitions, values.latency_samples};
        return Status::success();
    });
}

}  // extern "C"
