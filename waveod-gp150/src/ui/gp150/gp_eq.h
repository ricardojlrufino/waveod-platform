/*
 * The global EQ of the GP-150: waveod's (dsp/global_eq.h) after the chain, its parameters and ranges, edited on its
 * own screen (GLOBAL > EQ) and kept in the flash. The audio interrupt reads gp_eq as it is changed.
 */
#pragma once

#include <stdint.h>
#include "fw/globals_format.h"

struct gp_eq { int32_t on; float p[EQ_PARAMS]; };
extern struct gp_eq gp_eq;

/* the items of the screen: the EQ's switch, its eight stages in processing order, the level */
#define GP_EQ_STAGES 8
enum { EQ_ITEM_ON, EQ_ITEM_STAGE, EQ_ITEM_LEVEL = EQ_ITEM_STAGE + GP_EQ_STAGES, EQ_ITEMS };

void gp_eq_defaults(void);
int gp_eq_first(int stage);             /* its switch; frequency, Q (and gain) follow */
int gp_eq_has_gain(int stage);
void gp_eq_click(int item);             /* the EQ or the stage on / off */
void gp_eq_turn(int item, int encoder, int steps);      /* E1 frequency (or level), E2 Q, E3 gain */
