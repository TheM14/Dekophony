#pragma once

#include <cstdio>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

#include "bed_layout.h"

namespace dekophony::atmos {

enum class ByteOrder { Little, Big };

// The last sample can set the gain for the first. Keep the source planes
// at float precision on disk until the peak of the whole programme is known.
class MasterPcmSpool {
public:
    Status open(const std::string& output_path);
    Status append(const audio::ObjectAudioFrameView& frame, Statistics& stats);
    Status write_pcm24(const MasterLayout& layout, ByteOrder order, Statistics& stats,
                       const std::function<Status(std::string_view)>& sink);

private:
    std::unique_ptr<std::FILE, decltype(&std::fclose)> spool_{nullptr, &std::fclose};
    std::vector<float> block_;
};

}  // namespace dekophony::atmos
