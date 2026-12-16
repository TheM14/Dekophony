#pragma once

// Stage names used in status messages and error reports.
namespace dekophony::stage {
inline constexpr const char* kFoundation = "foundation";
// Stable diagnostic label for the C API and existing reports.
inline constexpr const char* kEac3 = "eac3_transport";
inline constexpr const char* kMultichannelPcm = "multichannel_pcm";
inline constexpr const char* kEmdf = "emdf";
inline constexpr const char* kJoc = "joc";
inline constexpr const char* kOamd = "oamd";
inline constexpr const char* kDsp = "dsp";
inline constexpr const char* kRender = "render";
inline constexpr const char* kOutput = "output";
}  // namespace dekophony::stage
