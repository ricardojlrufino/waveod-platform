/* The effect engine of the GP-150 (fx.c): the factory effects and the user's (vfx.h) in series. */
#pragma once

#include <stdint.h>

/* fx.c: the factory effects in series; names, parameters and order are gp_fx_* (ui/gp150/gp_model.h) */
#define FX_COUNT  4
#define FX_FRAMES 64
/* the models found, with the installed ones or without, FPU mode set: before the audio starts */
void fx_setup(int installed);
void fx_process(float *io, float *aux);
/* the entry of a model of a menu, 0 past the last; how many there are, whether this one is the user's */
const uint8_t *fx_entry(int menu, int index, int *count, int *installed);
int fx_reload(void);                /* native build: list the effects installed since the start; how many */
uint32_t fx_load_percent(void);     /* worst block since the last call */
