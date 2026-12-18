/*
 * A NAM capture as a block of the chain (nam/a2.h), in the memory the factory gives its NS ClONE module, which
 * waveod does not load: the network's state in the NS window of the OCRAM, its derived weights and short histories
 * in the NS window of the code. The pedal runs at 48 kHz, the rate NAM trains at: no resampler. One at a time.
 */
#pragma once

#include <stdint.h>

/* knobs: Gain, Volume, Bass, Middle, Treble, 0..100 with 50 = neutral, as engine/nam_block.c */
int gp_nam_load(uint32_t state, uint32_t state_size, uint32_t fast, uint32_t fast_size, const uint8_t *capture,
                const float *knobs);                    /* 0 = ready */
void gp_nam_process(uint32_t state, float *io, int frames, const float *knobs);
