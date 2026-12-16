#pragma once

#include <stdint.h>

#define DEKOPHONY_CORE_PCM_ABI_VERSION 1u

/* One complete 48 kHz frame. Samples are interleaved in the order shown. */
enum {
    DEKOPHONY_CORE_PCM_51 = 1,         /* L R C LFE Ls Rs */
    DEKOPHONY_CORE_PCM_REAR_71 = 2,    /* L R C LFE Lrs Rrs Ls Rs */
    DEKOPHONY_CORE_PCM_HEIGHT_512 = 3, /* L R C LFE Ls Rs Vhl Vhr */
    DEKOPHONY_CORE_PCM_TOP_512 = 4     /* L R C LFE Ls Rs Lts Rts */
};

#pragma pack(push, 8)
typedef struct dekophony_core_pcm_frame {
    uint32_t struct_size, abi_version;
    uint32_t layout, sample_rate;
    uint64_t pts_samples;
    uint32_t frame_samples;    /* 1536 per channel */
    uint32_t value_count;      /* 1536 * channels */
    const float* interleaved;
} dekophony_core_pcm_frame;
#pragma pack(pop)
