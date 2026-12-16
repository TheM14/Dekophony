#pragma once

// Internal ABI 6 dispatch for old hosts that resolve ejoc_* in dekophony_core.
#include "eac3joc_core.h"
#include "dekophony_equal_power.h"

struct dekophony_equal_power_legacy_v6 {
    decltype(&ejoc_speaker_layout_channel_count) speaker_layout_channel_count;
    decltype(&ejoc_speaker_renderer_create) speaker_renderer_create;
    decltype(&ejoc_speaker_renderer_destroy) speaker_renderer_destroy;
    decltype(&ejoc_speaker_renderer_reset) speaker_renderer_reset;
    decltype(&ejoc_speaker_renderer_last_error) speaker_renderer_last_error;
    decltype(&ejoc_speaker_renderer_process) speaker_renderer_process;
};

extern "C" DEKOPHONY_EQUAL_POWER_API const dekophony_equal_power_legacy_v6* DEKOPHONY_CALL dekophony_equal_power_legacy(void);
