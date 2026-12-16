#include "dekophony/multichannel_pcm.h"

#include <array>

namespace dekophony::multichannel {
namespace {

// The three supported WAV orders are prefixes of the same channel list.
constexpr std::array<Channel, 8> kWavChannelOrder{{
    {"FL",  false, {-1,  1, 0}},
    {"FR",  false, { 1,  1, 0}},
    {"FC",  false, { 0,  1, 0}},
    {"LFE", true,  {}},
    {"BL",  false, {-1, -1, 0}},
    {"BR",  false, { 1, -1, 0}},
    {"SL",  false, {-1,  0, 0}},
    {"SR",  false, { 1,  0, 0}},
}};

constexpr Layout kLayouts[] = {
    {"2.0", std::span{kWavChannelOrder}.first<2>()},
    {"5.1", std::span{kWavChannelOrder}.first<6>()},
    {"7.1", kWavChannelOrder},
};

}  // namespace

std::span<const Layout> layouts() { return kLayouts; }

const Layout* find_layout(std::string_view name, std::uint32_t channels) {
    const bool automatic = name.empty() || name == "auto";
    if (automatic && !channels) { return nullptr; }
    for (const auto& layout : kLayouts) {
        if ((automatic || name == layout.name) &&
            (!channels || layout.channels.size() == channels)) {
            return &layout;
        }
    }
    return nullptr;
}

}  // namespace dekophony::multichannel
