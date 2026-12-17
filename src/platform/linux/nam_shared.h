/*
 * NAM Full runs in waveod-nam, a 64-bit process on another core (the effects are 32-bit, and Full does not fit in a
 * block as 32-bit code). The two share this file. The audio thread writes a block and takes the result of the one
 * before, so Full is one block (1.33 ms) late. Fixed-size fields: the same layout in armhf and aarch64.
 */
#pragma once
#include <stdint.h>

#define NAM_SHARED_FRAMES 64

struct nam_shared {
    char path[512];                 /* the model to have loaded */
    uint32_t want;                  /* grows with each new path */
    uint32_t ready;                 /* the want it has loaded */
    uint32_t sent;                  /* blocks written; the futex the helper sleeps on */
    uint32_t done;                  /* the last one processed */
    float in[2][NAM_SHARED_FRAMES], out[2][NAM_SHARED_FRAMES];     /* by the block's number, odd or even */
};
