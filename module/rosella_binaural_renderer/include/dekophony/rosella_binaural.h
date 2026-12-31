#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "dekophony/binaural_renderer.h"

namespace dekophony::rosella {

enum class Profile : std::int32_t { Near = 1, Far = 2, Mid = 3 };
enum class Filterbank : std::int32_t { Public = 1, Captured = 2 };

struct Options {
    std::string model_path;  // UTF-8 path to a 48 kHz .personalized_headphone model
    Profile profile = Profile::Mid;  // initial value until an object's first mode command
    Filterbank filterbank = Filterbank::Public;
    double tail_seconds = 5.0;  // silence budget, rounded up with a guard block
};

// Loads the model once. On success the renderer owns all resources.
Status create(const Options& options, std::unique_ptr<binaural::Renderer>& renderer,
              std::string* model_summary = nullptr);

}  // namespace dekophony::rosella
