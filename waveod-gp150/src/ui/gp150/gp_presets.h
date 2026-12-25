/*
 * The presets of the GP-150: waveod's 240, numbered 1..240 on the screen, each with its four scenes (A..D) - the
 * blocks on / off and the values changed while editing the scenes - in waveod's own format (fw/wv_preset.h) and
 * log store (fw/wv_store.h).
 *
 * The store is 512 KB of the flash at 0xD00000: outside every update section (b ends at 0x535F88, f at 0xAC0000),
 * after the 100-slot capture store (0xC1B000) and blank on the pedal's diagnostic of 2026-12-06. It is written only
 * if it holds nothing but what this firmware left there; somebody else's data stays, and saving fails.
 */
#pragma once

#include <stdint.h>
#include "fw/preset_format.h"
#include "ui/gp150/gp_model.h"

#define GP_STORE_AT   0xd00000u
#define GP_STORE_SIZE 0x80000u

void gp_presets_init(void);                                     /* reads the store, writes nothing */
void gp_presets_name(int n, char out[PRESET_NAME_LEN + 1]);
int gp_presets_save(int n, const char *name);                   /* the chain and blocks in use; 0 = written */
void gp_presets_recall(int n);                                  /* preset n into gp_state and the effects */

/* A preset made on the computer (tools/gp150/presets.py) into preset n. */
enum gp_stored { GP_STORED, GP_STORE_BAD_RECORD, GP_STORE_NOT_WRITTEN };
int gp_presets_store(int n, const uint8_t *data, int len);

/* The editor of waveod (editor/box_msgs.c): where preset n comes from (0 stored by the user, 1 the factory's, 2 empty; place is
   the same numbering, as the list sends it), its record in waveod's format as it would be stored (one never saved: the factory's
   or the empty one), and the preset in play as a record, edits included. The length, -1 = no room or no such preset */
int gp_presets_origin(int n, int *place);
int gp_presets_read(int n, uint8_t *out, unsigned max);
int gp_presets_edited(uint8_t *out, unsigned max);
int gp_presets_erase(int n);                                    /* nothing stored there: the factory's again (the first ones), or empty; 0 = done */

/* A preset as the original's editor sees it: one block of each menu, by menu number. Of a menu repeated in the chain,
   the first; of one that is not there, "None", off, after the others. Scenes: the active one. */
#define GP_NO_EFFECT 0x06000003u        /* the original's id of "None" (and of the only effect of VOL) */
struct gp_preset_view {
    char name[PRESET_NAME_LEN + 1];
    int bpm;
    uint8_t order[GP_MENUS], on[GP_MENUS];      /* order: the menu in each place */
    uint32_t id[GP_MENUS];
    float knob[GP_MENUS][PRESET_KNOBS];
};
void gp_presets_view(int n, struct gp_preset_view *v);          /* the one in use: as it plays */

/* Settings of the pedal (gp_state's brightness, a4 and stomp): read at start, written when they differ. */
void gp_presets_settings_load(void);
void gp_presets_settings_save(void);
/* The settings back to the factory's (not written: gp_presets_settings_save); presets != 0: what was saved over
   the presets goes too. */
void gp_presets_factory(int presets);

/* The global MIDI table (gp_midi.h): read at start, written when it differs. */
void gp_presets_midi_load(void);
void gp_presets_midi_save(void);

/* The global EQ (gp_eq.h): read at start, written when it differs. */
void gp_presets_eq_load(void);
void gp_presets_eq_save(void);

/* Scenes. */
int gp_presets_scene_blocks(int scene);                         /* the blocks on in it, a bit a block */
void gp_presets_scene(int scene);                               /* keep the one in use, play this one */
void gp_presets_turned(int block, const float before[PRESET_KNOBS]);    /* after a value changed */
void gp_presets_new_model(int block);                           /* another effect there: its scene values go */
void gp_presets_placed(int block, int present);                 /* a block came back to the chain, or left it */
