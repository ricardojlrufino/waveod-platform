/*
 * The MIDI control table of the GP-150: what a control change does, in waveod's format (struct control with key
 * CK_MIDI + number, fw/preset_format.h). Each preset has its links, saved with it, and there is one global table for
 * all presets. A CC with links in the preset runs those, else its global ones, else its fixed meaning (gp_app.c).
 * The two screens (list and link editor) work on the lines below.
 */
#pragma once

#include <stdint.h>
#include "fw/preset_format.h"

#define GP_LINKS 16                     /* in a preset, and as many global */
#define GP_LINK_SHOWN 7                 /* lines of the list at once */

struct gp_links { int n; struct control c[GP_LINKS]; };

extern struct gp_links gp_links_preset, gp_links_global;

/* A link's source: a control change (1..127), the jack's expression pedal or one of its footswitches. */
enum { SRC_EXP = 128, SRC_FS1, SRC_FS2, SRC_LAST = SRC_FS2 };
int gp_midi_source(int key);
int gp_midi_key(int source);

/* the links of a whole control table: its MIDI, pedal and external footswitch ones */
void gp_midi_take(struct gp_links *to, const struct preset_controls *from);
void gp_midi_give(struct preset_controls *to, const struct gp_links *from);     /* appended */
/* a block left the chain or became another: the preset's links to it go */
void gp_midi_forget(int block);

/* the list: the preset's links, then the global ones, then "add" */
int gp_midi_items(void);
struct control *gp_midi_link(int i, int *global);      /* 0 = the "add" line, or past it */

/* the link editor's lines; those a link has no use for are not shown */
enum gp_field { LINK_CC, LINK_SCOPE, LINK_ACTION, LINK_TARGET, LINK_PARAM, LINK_MIN, LINK_MAX, LINK_LEARN,
                LINK_DELETE, LINK_FIELDS };
int gp_midi_fields(const struct control *l, uint8_t out[LINK_FIELDS]);

/* What a link does, as one choice. */
enum gp_act { ACT_BLOCK, ACT_BLOCK_INV, ACT_PARAM, ACT_FN, ACT_SCENE, ACT_NONE, ACT_COUNT };
int gp_midi_act(const struct control *l);

/* a new link at the end of the preset's table; its line, -1 = full */
int gp_midi_add(void);
void gp_midi_delete(int i);
/* field f of link i changed by `steps`; the line the link is on afterwards */
int gp_midi_edit(int i, int f, int steps);
/* the parameter a CA_PARAM link moves, as gp_fx_param counts them; -1 = the block has no such one */
int gp_midi_param(const struct control *l);
