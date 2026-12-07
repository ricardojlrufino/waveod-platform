/*
 * Navigation of the GP-150 (fx-studio devices/fx-valeton-gp150/fw_waveod_port/docs/ui-navegacao.md):
 *   E0 (the PARA encoder) turns: the highlight, a white frame, goes to the next clickable item;
 *   E0 pressed: a click; held 0.5 s: switches the highlighted block on / off (a bar fills meanwhile);
 *   BACK: one level up; held: home;
 *   E1 E2 E3: the three values at the bottom (home) or of the active row (edit); E0 never changes a value.
 */
#pragma once

#include "ui/gp150/gp_model.h"

#define GP_HOLD_MS 500
#define GP_PARAMS_MAX 12

enum gp_screen { GP_HOME, GP_EDIT };

/* focus: the highlighted item of the current screen */
enum { HOME_MENU, HOME_PRESET, HOME_BLOCK };                            /* then GP_BLOCKS blocks */
enum { EDIT_BACK, EDIT_TAB, EDIT_MODEL = EDIT_TAB + GP_BLOCKS, EDIT_ON, EDIT_ROW };    /* then the rows */

struct gp_state {
    int32_t screen;
    int32_t loaded, on;                 /* the effect that sounds */
    int32_t block, row;                 /* edit screen: the block shown and its active row of three */
    int32_t focus;
    int32_t hold;                       /* 0..100 while E0 is held on a block, else 0 */
};

struct gp_status {                      /* filled by the platform */
    uint32_t volume;                    /* 0..255 */
    uint32_t dsp;                       /* percent */
    uint32_t redraw_ms;                 /* the last redraw of the whole screen */
    int32_t meter_in, meter_out;        /* lit segments, 0..30 */
    int32_t audio_running, outputs_released;
    const char *crash;                  /* what ended the previous run, 0 = nothing */
};

extern struct gp_state gp_state;
extern struct gp_status gp_status;

void gp_app_init(void);
void gp_app_turn(int encoder, int steps, uint32_t now_ms);      /* 0 = E0 */
void gp_app_keys(int e0_down, int back_down, uint32_t now_ms);  /* debounced; call at every poll */
void gp_app_foot_a(void);                                       /* on / off */
void gp_app_foot_b(void);                                       /* next effect */
void gp_app_meters(float in, float out);                        /* peaks of 0..1 of full scale, every 50 ms */
int gp_app_rows(void);                                          /* rows of the edit screen's block */
