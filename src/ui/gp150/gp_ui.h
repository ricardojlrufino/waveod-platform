/*
 * Screens of the GP-150 (320 x 240), drawn with LVGL: the same code on the pedal (board/gp150) and in the PC
 * simulator (sim_main.c). Home and block editing of the approved drawings (fx-studio
 * devices/fx-valeton-gp150/fw_waveod_port/docs/ui-navegacao.md); the state is gp_app.h's.
 */
#pragma once

#define GP_UI_W 320
#define GP_UI_H 240

void gp_ui_create(void);        /* on the active screen of the default display */
void gp_ui_show(void);          /* redraws only what differs from gp_state / gp_status */
