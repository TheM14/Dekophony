/* ADM BWF and DAMF master export. File paths are UTF-8. */
#pragma once

#include "dekophony_object_audio.h"

#if defined(_WIN32)
  #if defined(dekophony_atmos_master_EXPORTS)
    #define DEKOPHONY_ATMOS_MASTER_API __declspec(dllexport)
  #else
    #define DEKOPHONY_ATMOS_MASTER_API __declspec(dllimport)
  #endif
#else
  #define DEKOPHONY_ATMOS_MASTER_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DEKOPHONY_ATMOS_MASTER_ABI_VERSION 1u
DEKOPHONY_ATMOS_MASTER_API uint32_t DEKOPHONY_CALL dekophony_atmos_master_abi_version(void);
DEKOPHONY_ATMOS_MASTER_API const char* DEKOPHONY_CALL dekophony_atmos_master_last_error(const char** stage);

typedef struct dekophony_atmos_master dekophony_atmos_master;
typedef struct dekophony_atmos_master_config {
    uint32_t struct_size, abi_version;
    uint32_t format;          /* 0 ADM BWF, 1 DAMF */
    uint32_t binaural_mode;   /* default: 0 off, 1 near, 2 far, 3 mid, 4 unspecified */
    uint32_t trajectory_mode; /* 0 compact, 1 dense64 (ADM only) */
    const char* bed_layout;   /* NULL selects the format default */
    const dekophony_program_trim* adm_trim;
} dekophony_atmos_master_config;

typedef struct dekophony_atmos_master_stats {
    const char* bed_layout;   /* borrowed until next write, finalize or destroy */
    uint32_t tracks;          /* bed + inputs while writing, final physical count after splitting */
    uint64_t samples, transitions;
    double input_peak, attenuation_db, output_peak;
} dekophony_atmos_master_stats;

static inline void dekophony_atmos_master_config_init(dekophony_atmos_master_config* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->struct_size = sizeof(*cfg);
    cfg->abi_version = DEKOPHONY_ATMOS_MASTER_ABI_VERSION;
    cfg->binaural_mode = 3;
}

/* Index the validation issues from zero. Returns OK after the last issue. */
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_validate(
    const dekophony_atmos_master_config* config, uint32_t index, uint32_t* issue_count);
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_contains_path(
    const char* manifest, const char* path, uint32_t* member);
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_open(
    const char* path, const dekophony_atmos_master_config* config, dekophony_atmos_master** out);
/* The first accepted frame fixes the full-band plane count (0..118) for the master. */
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_write(
    dekophony_atmos_master* master, const dekophony_object_frame* frame);
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_finalize(dekophony_atmos_master* master);
DEKOPHONY_ATMOS_MASTER_API int32_t DEKOPHONY_CALL dekophony_atmos_master_get_stats(
    const dekophony_atmos_master* master, dekophony_atmos_master_stats* out);
/* Destroying an unfinished master aborts it and releases scratch storage. */
DEKOPHONY_ATMOS_MASTER_API void DEKOPHONY_CALL dekophony_atmos_master_destroy(dekophony_atmos_master* master);

#ifdef __cplusplus
} /* extern "C" */
#endif
