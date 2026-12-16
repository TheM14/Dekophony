#include "binaural_backend.h"

#include "dekophony_core.h"
#include "foundation/stages.h"

namespace dekophony::binaural_backend {
namespace {

static_assert(int(DEKOPHONY_BINAURAL_NEAR) == int(DEKOPHONY_ROSELLA_NEAR) &&
              int(DEKOPHONY_BINAURAL_FAR) == int(DEKOPHONY_ROSELLA_FAR) &&
              int(DEKOPHONY_BINAURAL_MID) == int(DEKOPHONY_ROSELLA_MID));
static_assert(int(DEKOPHONY_ROSELLA_FILTERBANK_PUBLIC) == int(DEKOPHONY_ROSELLA_PUBLIC) &&
              int(DEKOPHONY_ROSELLA_FILTERBANK_CAPTURED) == int(DEKOPHONY_ROSELLA_CAPTURED));

Status from_renderer(std::int32_t code) {
    if (code == DEKOPHONY_OK) { return Status::success(); }
    const char* stage = nullptr;
    const char* message = dekophony_rosella_last_error(&stage);
    return Status::fail(static_cast<dekophony_error>(code), stage, message);
}

Status no_buffer() {
    return Status::fail(DEKOPHONY_ERR_OUT_OF_MEMORY, stage::kRender, "cannot allocate Rosella output");
}

}  // namespace

bool Output::prepare() {
    if (!pcm_) { pcm_.reset(dekophony_rosella_pcm_create()); }
    return pcm_ != nullptr;
}

std::span<const double> Output::samples() const {
    if (!pcm_) { return {}; }
    std::uint64_t pairs = 0;
    const double* data = dekophony_rosella_pcm_data(pcm_.get(), &pairs);
    return {data, static_cast<std::size_t>(pairs) * 2u};
}

Status Renderer::open(const std::string& model_path, std::uint32_t profile,
                      std::uint32_t filterbank, double tail_seconds, std::string* summary) {
    if (dekophony_rosella_abi_version() != DEKOPHONY_ROSELLA_ABI_VERSION) {
        return Status::fail(DEKOPHONY_ERR_NOT_SUPPORTED, stage::kRender, "Rosella ABI version mismatch");
    }
    dekophony_rosella_config config;
    dekophony_rosella_config_init(&config);
    config.model_path = model_path.c_str();
    config.profile = profile;
    if (filterbank) { config.filterbank = filterbank; }
    config.tail_seconds = tail_seconds;
    dekophony_rosella_renderer* instance = nullptr;
    auto status = from_renderer(dekophony_rosella_create(&config, &instance));
    if (status.ok()) {
        renderer_.reset(instance);
        if (summary) { *summary = dekophony_rosella_model_summary(instance); }
    }
    return status;
}

Status Renderer::render(const audio::ObjectAudioFrameView& frame, Output& output) {
    dekophony_object_frame input{};
    const auto code = writer_.write(frame, input);
    if (code != DEKOPHONY_OK) { return Status::fail(code, stage::kRender, "invalid object frame"); }
    if (!output.prepare()) { return no_buffer(); }
    return from_renderer(dekophony_rosella_render(renderer_.get(), &input, output.pcm_.get()));
}

Status Renderer::finish(Output& output) {
    if (!output.prepare()) { return no_buffer(); }
    return from_renderer(dekophony_rosella_finish(renderer_.get(), output.pcm_.get()));
}

Status Renderer::reset() {
    return from_renderer(dekophony_rosella_reset(renderer_.get()));
}

binaural::Stats Renderer::stats() const {
    dekophony_rosella_stats values{};
    dekophony_rosella_get_stats(renderer_.get(), &values);
    return {values.input_samples, values.metadata_updates, values.transitions, values.latency_samples};
}

}  // namespace dekophony::binaural_backend
