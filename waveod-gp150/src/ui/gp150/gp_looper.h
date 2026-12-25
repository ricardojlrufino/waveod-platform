/*
 * The looper on the GP-150: waveod's engine (engine/looper.h) at 48 kHz, its buffer in the SDRAM above 32 MB, and
 * what its screen does (GLOBAL > LOOPER). The loop plays on when the screen is left.
 */
#pragma once

#include <stdint.h>

enum { LOOPER_REC_ITEM, LOOPER_STOP_ITEM, LOOPER_UNDO_ITEM, LOOPER_CLEAR_ITEM, LOOPER_HALF_ITEM, LOOPER_REV_ITEM,
       LOOPER_AUTO_ITEM, LOOPER_ITEMS };

struct gp_looper { int32_t rec, play, post, rev, half; };      /* levels 0..100; after the chain */
extern struct gp_looper gp_looper;

void gp_looper_init(void);
void gp_looper_click(int item);
void gp_looper_turn(int encoder, int steps);    /* E1 record level, E2 play level, E3 PRE / POST (while empty) */
void gp_looper_main(void);                      /* footswitch A: record, play, overdub in turn */
void gp_looper_other(void);                     /* footswitch B: stop / play */
void gp_looper_clear(void);                     /* footswitch B held */
