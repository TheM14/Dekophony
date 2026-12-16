#pragma once

#include "dekophony/metadata_inspection.h"
#include "dekophony/rebuilder.h"
#include "dekophony_joc.h"

namespace dekophony::joc_backend {

// Each queue slot owns its buffer. Moving a slot leaves all borrowed pointers
// within the module intact, even if the rebuilder is already on the next frame.
class Output {
public:
    const dekophony_object_frame* frame() const { return dekophony_joc_output_frame(output_.get()); }
    std::optional<rebuild::BedDescription> describe_bed() const;

private:
    friend class Rebuilder;
    std::unique_ptr<dekophony_joc_output, decltype(&dekophony_joc_output_destroy)>
        output_{nullptr, dekophony_joc_output_destroy};
};

class Rebuilder {
public:
    Status open(const rebuild::Options& options);
    Status push_metadata(std::span<const std::uint8_t> bytes);
    Status finish_metadata();
    audio::CoreLayout layout() const;
    bool ready() const { return dekophony_joc_ready(session_.get()) != 0; }
    Status rebuild_view(const audio::CorePcmView& pcm, Output& output);
    dekophony_joc_statistics stats() const;

private:
    std::unique_ptr<dekophony_joc_rebuilder, decltype(&dekophony_joc_destroy)>
        session_{nullptr, dekophony_joc_destroy};
};

Status inspect_metadata(std::span<const std::uint8_t> bytes, std::uint64_t index,
                        std::optional<dekophony_joc_summary>& summary);
std::optional<audio::ProgramTrim> probe_trim(std::span<const std::uint8_t> bytes);

}  // namespace dekophony::joc_backend
