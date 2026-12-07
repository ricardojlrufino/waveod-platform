/*
 * What the screen and the navigation need from whoever runs the effects: board/gp150 on the pedal, sim_main.c on
 * the PC. One block per category; one effect sounds at a time.
 */
#pragma once

#include <stdint.h>

#define GP_BLOCKS 4

struct gp_param { const char *name; float min, max, step, value; };

const char *gp_fx_tab(int block);               /* "DRV", "MOD", "DLY", "RVB" */
const char *gp_fx_name(int block);
int gp_fx_params(int block);
void gp_fx_param(int block, int k, struct gp_param *out);
int gp_fx_turn(int block, int k, int steps);    /* kept in range and on its steps; whether it changed */
void gp_fx_select(int block, int on);           /* loads the block's effect if it is another, sets its bypass */
