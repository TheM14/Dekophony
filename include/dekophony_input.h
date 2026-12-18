#pragma once

#include <stdint.h>

/* Optional container input selection. Zero-initialize for automatic selection.
 * Strings are UTF-8 and borrowed only for the duration of the call. */
typedef struct dekophony_input_selection {
    uint64_t track_id;        /* MP4 track_ID, Matroska TrackNumber or TS PID */
    uint16_t program_number;  /* TS program_number */
    const char* language;     /* preferred language tag */
    const char* init_segment; /* matching MP4 initialization file for a media segment */
} dekophony_input_selection;
