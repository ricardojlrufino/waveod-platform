/*
 * What the screen and the navigation need from whoever runs the effects: board/gp150 on the pedal, sim_main.c on
 * the PC. 12 blocks, each of any of the original's 12 menus (PRE WAH DST NS AMP NR CAB EQ MOD DLY RVB VOL), several
 * of a menu too, each with one model loaded; they sound in series, in the order of the chain. "block" below is one
 * of the 12, "menu" its kind.
 */
#pragma once

#include <stdint.h>

#define GP_BLOCKS 12
#define GP_MENUS 12
#define GP_MENU_NS 3
#define GP_MENU_CAB 6
#define GP_MENU_DST 2
#define GP_MENU_DLY 9
#define GP_KNOBS 15

/* synced: the value is a note division of the tempo, 0..10 (1/1 .. 1/16) */
struct gp_param { const char *name; float min, max, step, value; int synced; };

/* a model described without being loaded (a stored preset's block): its name and parameters as gp_fx_param gives them */
struct gp_peek {
    const char *name;
    int n, knob[GP_KNOBS];
    struct gp_param param[GP_KNOBS];
};
/* the model of `menu` with this id (else the one at `index`), looked at but not loaded; 0 when there is none, or this build cannot */
int gp_fx_peek(int menu, int index, uint32_t id, struct gp_peek *out);

/* the models of a menu, whether or not a block of it is in the chain (the catalogue of the remote editors); 0 = this build has no list */
struct gp_item {
    const char *name, *type;
    uint32_t id;                                                /* as gp_app_remote_model takes it */
    int cost;                                                   /* DSP, of 100 for the whole chain */
    int n;                                                      /* its parameters, in the order gp_fx_param gives them */
    struct { const char *name; float min, max, step, def; uint8_t knob, sync; } param[GP_KNOBS];  /* sync: 0x1N follows the tempo while knob N is on, 0x2M is that switch */
};
int gp_fx_items(int menu);
int gp_fx_item(int menu, int i, struct gp_item *out);           /* 1 = written */

/* the block's menu, -1 = none */
int gp_fx_menu(int block);
/* the block becomes one of `menu` with its first model (-1: nothing, its memory freed); the same menu changes
   nothing. -1: no memory for it, the block is left with none */
int gp_fx_assign(int block, int menu);

/* the models of a block; a block with none (empty, or NS: it needs a capture) takes no part */
int gp_fx_models(int block);
const char *gp_fx_model_name(int block, int i);
const char *gp_fx_model_type(int block, int i);
int gp_fx_model_cost(int block, int i);         /* DSP cost, of 100 for the whole chain */
int gp_fx_model(int block);                     /* the loaded one */
uint32_t gp_fx_model_id(int block, int i);      /* the same across versions of the library */
uint32_t gp_fx_cab_id(int i);                   /* the original's id of cabinet i (its gp_fx_model_id is i) */
void gp_fx_load(int block, int i);              /* with its default values; mute around it */

/* of the loaded model */
const char *gp_fx_name(int block);
int gp_fx_cost(int block);
int gp_fx_params(int block);
void gp_fx_param(int block, int k, struct gp_param *out);
int gp_fx_param_knob(int block, int k);         /* its place in gp_fx_knobs (the preset's knob number) */
int gp_fx_turn(int block, int k, int steps);    /* kept in range and on its steps; whether it changed */
int gp_fx_param_knob(int block, int k);         /* the place of parameter k in gp_fx_knobs */
void gp_fx_set(int block, int k, float value);  /* a value as gp_fx_param gave it */
/* the parameter at place `knob` of gp_fx_knobs, kept in range; whether it changed */
int gp_fx_set_knob(int block, int knob, float value);
void gp_fx_knobs(int block, float out[GP_KNOBS]);               /* all the module reads, the hidden ones too */
void gp_fx_set_knobs(int block, const float in[GP_KNOBS]);

/* a slot of the user's was written or erased (gp_slots.h) */
void gp_fx_slots_changed(void);

void gp_fx_enable(int block, int on);           /* the module does its own bypass */
struct chain_prog;
/* the blocks in the chain in path order, and the routing's steps over them (engine/chain.h; n = 0: in series) */
void gp_fx_order(const uint8_t *blocks, int n, const struct chain_prog *prog);
void gp_fx_mute(int on);                        /* the output faded out around a change */
/* mono_r: output R is a copy of L; no_cab: bit 0 = output L, bit 1 = output R without the cabinet */
void gp_fx_outputs(int mono_r, int no_cab);
/* the tempo the synced parameters and the modules follow */
void gp_fx_tempo(int bpm);
/* The EXP / FS jack: what is plugged there (enum gp_jack). */
enum gp_jack { JACK_FS, JACK_EXP, JACK_MIDI, JACK_COUNT };
void gp_jack(int mode);
