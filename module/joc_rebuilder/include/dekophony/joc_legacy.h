#pragma once

// Internal ABI 6 dispatch for old hosts that resolve ejoc_* in dekophony_core.
#include "eac3joc_core.h"
#include "dekophony_joc.h"

struct dekophony_joc_legacy_v6 {
    decltype(&ejoc_abi_version) abi_version;
    decltype(&ejoc_build_info) build_info;
    decltype(&ejoc_renderer_create) renderer_create;
    decltype(&ejoc_renderer_destroy) renderer_destroy;
    decltype(&ejoc_renderer_reset) renderer_reset;
    decltype(&ejoc_renderer_set_threads) renderer_set_threads;
    decltype(&ejoc_renderer_thread_count) renderer_thread_count;
    decltype(&ejoc_renderer_last_error) renderer_last_error;
    decltype(&ejoc_renderer_process) renderer_process;
    decltype(&ejoc_renderer_render_frame) renderer_render_frame;
};

extern "C" DEKOPHONY_JOC_API const dekophony_joc_legacy_v6* DEKOPHONY_CALL dekophony_joc_legacy(void);
