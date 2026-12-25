/*
 * Navigation of the GP-150 (docs/gp150/ui_navigation.md):
 *   E0 (the PARA encoder) turns: the highlight, a white frame, goes to the next clickable item;
 *   E0 pressed: a click; held 0.5 s on a block of the edit screen: picks it up to move it (a bar fills meanwhile).
 *     A picked block: E0 turns to move it, a click puts it down, BACK leaves the
 *     chain as it was, footswitch A (its LED lit) takes it out of the chain;
 *   EDIT: the edit screen: the chain on top, the selected block below. The chain of the home screen only shows;
 *   the chain is free: a click on an empty place adds a block of any menu there, as many of one as the DSP and the
 *     memory allow. The models screen opens with E1 going through the menus; a click keeps it, BACK leaves the place
 *     empty;
 *   BACK: from the block's controls (ON, the model, the pages, EDIT ^) to the block in the chain; from the chain or
 *     the top bar, home;
 *   E1 E2 E3: the three values at the bottom; more than three go in pages, turned by the arrows at their sides;
 *   presets are numbers (01, 02 ...), each with four scenes, A..D. A scene keeps the blocks on / off and the
 *     values changed once a scene was picked (as in waveod). The C button (edit) goes to the next one;
 *   footswitches on the home screen: A the previous preset, B the next one;
 *   on the edit screen: A selects the previous block of the chain, B the next one (the ON button of E0 switches); The block under the highlight
 *     is shown, and a click selects it and takes the highlight to its model;
 *   a click on the model's name: the list of models. E0 goes through them, each loaded to be heard as the highlight
 *     rests on it (E3 does the same); E2 goes from type to type and E1 to another block of the chain; a click keeps
 *     it, BACK (or EDIT) brings the former one back;
 *   the DSP cost counts the blocks that are on: one that would pass 100 does not turn on, nor is its model loaded;
 *   footswitch A or B held 0.5 s: the previous / next preset. A preset is left as it is stored: what was not
 *     saved is gone (a * by the name says there is something to save);
 *   stomp mode (home screen; E0 held there goes to the next mode, as the
 *     mode button does: presets, stomp, scenes; BACK goes back to presets): A and B turn the blocks given to
 *     each on / off, together: they follow the first one. Which blocks, part of the preset: CONTROLS in the menu.
 *     Holding A / B still goes to the previous / next preset. The mode is kept in the flash as it changes;
 *   scene mode (home screen): a card a scene with the blocks it has on; A the scene before, B the next, around; holding A / B the
 *     previous / next preset; E0 on a card picks it;
 *   BT: the Bluetooth radio on / off; its sign at the top right (no
 *     focus): dim off, grey asked, blue on, green connected;
 *   the preset in use is kept in the flash 2 s after it changes, and is the one loaded at start;
 *   the GLOBAL key opens GLOBAL from anywhere, and closes it (BACK too: to where it was opened from);
 *   stomp mode: each foot's card on the home screen is clickable and opens CONTROLS; up to 4 blocks a foot;
 *   the edit screen shows the DSP cost of the chain at the top (of 100);
 *   the menu button (home, edit): CHAIN, TUNER, PRESETS, CONTROLS, GLOBAL;
 *   EDIT ^ on the edit screen: all the values of the block, in rows of three; E0 picks the row (or ON), E1..E3
 *     change it; BACK returns;
 *   tuner: also A and B pressed together and released within 1 s (held 1 s is still the update mode). The output
 *     is muted; E1 moves the A4 reference; BACK, E0 or a footswitch leaves;
 *   GLOBAL > EQ: E0 goes through the EQ switch, the eight bands and the level, the curve above; a click turns the one
 *     highlighted on / off; E1 frequency, E2 Q, E3 gain; BACK returns to GLOBAL. Kept in the flash on leaving;
 *   GLOBAL > LOOPER: footswitch A records, plays and overdubs in turn, B stops / plays, B held erases, both acting
 *     as they go down; E0 goes through the same as buttons, UNDO, half speed, reverse and auto record; E1 / E2 record
 *     and play levels, E3 before or after the chain (while empty). The loop plays on after BACK;
 *   GLOBAL > USB AUDIO: E1 / E2 what the computer records on channel 1 / 2, the effect's output (WET) or the guitar
 *     (DRY);
 *   MIDI (menu): the control changes linked, the preset's (P) then the global ones (G), and + to add one; a click opens
 *     the link: E0 goes through its lines, E1..E3 change the one highlighted (E2 ten at a time); LEARN takes the next
 *     CC received, DELETE removes it. The preset's are saved with it (SAVE), the global ones on leaving;
 *   CONTROLS: E0 goes through the blocks of the chain; footswitch A / B gives the block to that foot or takes it
 *     away (a click goes through none, A, B, both); SAVE stores it with the preset;
 *   the tempo is the preset's: GLOBAL > TEMPO (E1; a click of E0 on it taps), and in stomp mode a footswitch with no
 *     block taps it, its LED on the beat. The sync switches of the effects turn a time or a rate into a division;
 *   GLOBAL: E0 goes through the items, E1..E3 change the values of the one highlighted, shown below: OUTPUT
 *     (output R stereo / a copy of L; L and R without the cabinet), TEMPO, DISPLAY
 *     (brightness, time to go dark, language), FOOTSWITCHES (preset / stomp / scenes), TUNER (A4), BLUETOOTH, ABOUT, RESET (settings,
 *     or settings and every saved preset) and UPDATE; the last two take two clicks. Kept in the flash
 *     on leaving the screen;
 *   the screen goes dark after the time set without a control being touched (never by default, not in the
 *     tuner); any control lights it again and does its job too;
 *   a click on the preset's name (home or edit): the list. E0 or E3 goes through it, E1 ten by ten, E2 fifty; a
 *     click loads, BACK leaves;
 *   SAVE (the key): where to, and the name. E1 / E2 change the destination (one /
 *     ten), E0 moves between it, the name and SAVE; SAVE again saves at once;
 *   the name: E0 goes through the keys, a click types at the cursor; E1 moves the cursor, E2 the highlight row by
 *     row; BACK drops the changes. The presets are saved in the flash (gp_presets.h).
 */
#pragma once

#include "ui/gp150/gp_model.h"
#include "ui/gp150/gp_presets.h"

#define GP_HOLD_MS 500
#define GP_NO_MEMORY 2                  /* gp_state.full */
#define GP_STOMP_HOLD_MS 1000           /* footswitch B held on the looper: erases */
#define GP_PARAMS_MAX 12
#define GP_PLACES 12                    /* of the chain */
#define GP_PRESETS PRESET_COUNT
#define GP_SCENES 4                    /* of each preset: A..D */
#define GP_NAME_MAX 16
#define GP_KEYS_PER_ROW 13

enum gp_screen { GP_HOME, GP_EDIT, GP_MODELS, GP_LIST, GP_SAVE, GP_NAME, GP_MENU, GP_FULL, GP_CONTROLS, GP_TUNER,
                 GP_GLOBAL, GP_MIDI, GP_LINK, GP_EQ_SCREEN, GP_LOOPER };

/* focus: the highlighted item of the current screen */
enum { HOME_MENU, HOME_MODE, HOME_PRESET, HOME_FOOT_A, HOME_FOOT_B,                 /* the feet: stomp mode */
       HOME_SCENE_A, HOME_SCENE_B, HOME_SCENE_C, HOME_SCENE_D,                      /* the cards: scene mode */
       HOME_ITEMS };
/* what the footswitches do: gp_state.stomp */
enum { FEET_PRESETS, FEET_STOMP, FEET_SCENES, FEET_MODES };
#define GP_FOOT_MAX 4                   /* blocks of a footswitch */
/* the edit screen, in reading order from the chain on; the top bar comes after the values */
enum { EDIT_PLACE, EDIT_ON = EDIT_PLACE + GP_PLACES, EDIT_MODEL, EDIT_FULL, EDIT_PREV, EDIT_NEXT, EDIT_MENU,
       EDIT_HOME, EDIT_NAME, EDIT_SCENE, EDIT_ITEMS };
enum { SAVE_DEST, SAVE_NAME, SAVE_OK, SAVE_ITEMS };
enum { MENU_CHAIN, MENU_TUNER, MENU_PRESETS, MENU_CONTROLS, MENU_GLOBAL, MENU_MIDI, MENU_ITEMS };
enum { FULL_ON, FULL_ROW };             /* then FULL_ROW + n: the rows of values */
enum { GLOBAL_OUTPUT, GLOBAL_TEMPO, GLOBAL_DISPLAY, GLOBAL_FEET, GLOBAL_TUNER, GLOBAL_BT, GLOBAL_ABOUT, GLOBAL_RESET, GLOBAL_UPDATE,
       GLOBAL_EQ, GLOBAL_LOOPER, GLOBAL_USB, GLOBAL_ITEMS };
#define GP_A4_MIN 430
#define GP_A4_MAX 450
#define GP_BRIGHTNESS_MIN 10
#define GP_BPM_MIN 40
#define GP_BPM_MAX 300

struct gp_state {
    int32_t screen;
    int32_t sel;                        /* the selected block: knobs, footswitch A, edit screen */
    int32_t row;                        /* edit screen: the page of three values */
    int32_t focus;
    int32_t hold;                       /* 0..100 while E0 is held on an item that takes it, else 0 */
    int32_t moving, at;                 /* edit screen: a block is picked up, and where it is */
    int32_t on[GP_BLOCKS];
    int32_t chain[GP_PLACES];           /* the block in each place, -1 = empty */
    int32_t preset;
    int32_t cursor;                     /* models screen: the model highlighted */
    int32_t full;                       /* a block did not turn on for lack of DSP (GP_NO_MEMORY: was not added) */
    int32_t pick;                       /* list and save screens: the preset highlighted / to write */
    int32_t changed;                    /* something to save */
    int32_t caret;                      /* name screen: the position in the name */
    char name[GP_NAME_MAX + 1];         /* save and name screens */
    int32_t save_failed;                /* the last save did not write */
    int32_t scene;                      /* 0..3: A..D */
    int32_t stomp;                      /* footswitches: FEET_* */
    int32_t stomp_blocks[2];            /* of the preset: the blocks of footswitch A and B, a bit a block */
    int32_t brightness;                 /* of the screen, GP_BRIGHTNESS_MIN..100 */
    int32_t a4;                         /* the tuner's reference, Hz */
    int32_t confirm;                    /* global: the update button was clicked once */
    int32_t update;                     /* the platform is to restart into the update mode */
    int32_t bt;                         /* the Bluetooth radio asked on (BT key); kept with the settings */
    int32_t foot_full;                  /* controls: 1 / 2 = footswitch A / B already has GP_FOOT_MAX */
    int32_t screen_off;                 /* minutes without a control until the screen goes dark, 0 = never */
    int32_t dark;                       /* it has: the platform puts the backlight out */
    int32_t used_at;                    /* ms of the last control touched */
    int32_t wipe;                       /* global, reset: 0 = the settings, 1 = the saved presets too */
    int32_t done;                       /* global: the reset was made */
    int32_t mono_r;                     /* output R: 0 = stereo, 1 = a copy of L */
    int32_t no_cab;                     /* bit 0 = output L, bit 1 = R without the cabinet */
    int32_t bpm;                        /* of the preset */
    int32_t language;                   /* enum i18n_lang; kept with the settings */
    int32_t adding;                     /* models screen: the block being chosen is new */
    /* of the preset: the routing, waveod's (model/route.h). The places are its cells: 0..5 row 1, 6..11 row 2 */
    int32_t route_mode, split, merge;
    int32_t joint[6];                   /* enum route_joint */
    int32_t link;                       /* link editor: the line of the list being edited (gp_midi.h) */
    int32_t learning;                   /* link editor: the next CC received becomes the link's */
    int32_t links_full;                 /* MIDI list: there is no room for another */
    int32_t usb_dry;                    /* bit 0 = the computer records L dry, bit 1 = R; 0 = wet, as made */
    int32_t jack;                       /* enum gp_jack; kept with the settings */
};

struct gp_status {                      /* filled by the platform */
    uint32_t volume;                    /* 0..255 */
    uint32_t dsp;                       /* percent */
    uint32_t redraw_ms;                 /* the last redraw of the whole screen */
    int32_t meter_in, meter_out;        /* lit segments, 0..30 */
    int32_t audio_running, outputs_released;
    const char *crash;                  /* what ended the previous run, 0 = nothing */
    int32_t tuner_valid, tuner_note, tuner_octave;              /* note: 0 = C .. 11 = B */
    int32_t tuner_cents, tuner_hz10;    /* -50..50; tenths of Hz */
    int32_t bt;                         /* 0 off, 1 asked, 2 on, 3 a computer or phone connected */
    int32_t battery_mv;                 /* 0 = not known */
    int32_t charging;                   /* the charger's status pin */
};

extern struct gp_state gp_state;
extern struct gp_status gp_status;

void gp_app_init(void);
void gp_app_outputs(void);              /* mono_r / no_cab to whoever runs the effects, faded */
void gp_app_wake(void);                 /* a control of the platform's was touched (the VOL knob) */
void gp_app_turn(int encoder, int steps, uint32_t now_ms);      /* 0 = E0 */
void gp_app_keys(int e0_down, int back_down, int edit_down, int save_down, uint32_t now_ms);  /* debounced; every poll */
/* name screen: key i of the keyboard: a character, or delete / OK at the end; 0 past the last */
const char *gp_app_key(int i);
void gp_app_foot_a(void);
void gp_app_foot_b(void);
void gp_app_preset(int step);                                   /* -1 / +1, around the end */
/* a footswitch held alone (foot 0 = A, 1 = B) for gp_app_foot_hold_ms; both released before the update combo */
void gp_app_foot_hold(int foot);
int gp_app_foot_hold_ms(int foot);
void gp_app_foot_both(void);
/* a MIDI control change: what its links say (gp_midi.h), else its fixed meaning as in waveod: 24 / 25 preset down /
   up, 30 scene, 31 footswitches (0 preset, 1 stomp, 2 scenes, else the next), 43..54 the 1st..12th block of the chain off
   (< 64) / on, 58 tuner, 69 tempo (40 + value, the high bits in 68), 70 tap */
void gp_app_cc(int cc, int value);
void gp_app_program(int n);             /* a MIDI program change: preset n (from 0) */
/* The jack's footswitch n (0 = FS1) pressed, and its expression pedal at 0..127 (heel to toe): their links; a
   footswitch with none steps the preset (FS1 down, FS2 up). */
void gp_app_ext(int n);
void gp_app_pedal(int value);
void gp_app_bt(void);                   /* the BT key */
void gp_app_global(void);               /* the GLOBAL key: its screen, again to leave */
int gp_app_led(int foot);               /* 1 = lit, 0 = dark; -1 = the screen has nothing to say with it */
int gp_app_scene_blocks(int scene);     /* the blocks on in it, a bit a block */
int gp_app_stomp_on(int foot);          /* its blocks are on (the first of the chain says) */
int gp_app_stomp_block(int foot, int k);                        /* its k-th block in the chain, -1 = no more */
/* a record from the computer into preset n (gp_presets.h); the preset in use is loaded again if it is that one */
int gp_app_store(int n, const uint8_t *record, int len);
const char *gp_app_preset_name(void);
int gp_app_can_delete(void);                                    /* a picked block that may leave the chain */
void gp_app_meters(float in, float out);                        /* peaks of 0..1 of full scale, every 50 ms */
int gp_app_shown(void);                                         /* the block whose values are on the screen */
int gp_app_rows(void);                                          /* its pages of three values */
int gp_app_row(void);                                           /* and the one shown */
int gp_app_blocks(void);                                        /* effect blocks in the chain */
int gp_app_block(int k);                                        /* the k-th of them */
int gp_app_place(int block);                                    /* where it is, -1 = not in the chain */
/* What the original's editor asks for (board/gp150/suite.h), blocks by menu: the first of it in the chain. The rules
   of the controls hold: nothing goes on or is loaded past the DSP. */
void gp_app_playing(struct gp_preset_view *v);                  /* without the name and the tempo */
void gp_app_remote_preset(int n);                               /* what was not saved is gone; the one in use: nothing */
void gp_app_remote_scene(int n);                                 /* 0..3, as a footswitch link picks it */
void gp_app_remote_bpm(int bpm);                                 /* the preset's tempo, kept in its range */
void gp_app_remote_reload(void);                                /* the one in use read again from the store: its edits are gone */
void gp_app_remote_on(int menu, int on);
void gp_app_remote_model(int menu, uint32_t id);                /* a block is added if there is none; "None": off */
void gp_app_remote_knob(int menu, uint32_t id, int knob, float value);  /* id: the effect it is meant for */
void gp_app_remote_order(const uint8_t menus[GP_MENUS]);        /* repeated blocks keep their places */
int gp_app_remote_save(int n, const char *name);                /* 0 = written; n is then the preset in use */
/* The routing and the blocks, as the panel sees them: bytes only */
struct gp_route_view {
    uint8_t mode, split, merge, zero;
    uint8_t joint[6], zero2[2];
    uint8_t cell[GP_BLOCKS];            /* by block: 0..11; 0xff = not in the chain */
    uint8_t menu[GP_BLOCKS];            /* by block; 0xff = not in the chain */
};
void gp_app_route(struct gp_route_view *v);
void gp_app_remote_route(const struct gp_route_view *v);        /* by block: moved, or removed (cell 0xff) */
/* Who asked for the routing speaks of blocks, not of menus: the `menu` of the calls above is then a block, and so
   are the indexes of gp_app_playing's view (its order is the path) */
void gp_app_remote_blocks(int on);
int gp_app_by_block(void);
int gp_app_path(uint8_t order[GP_BLOCKS]);                      /* the blocks as the audio runs them */
void gp_app_remote_add(int block, int menu, int cell, uint32_t id);     /* a free block into an empty place */
int gp_app_cost(void);                                          /* DSP cost of the chain */
int gp_app_battery(int mv);                                     /* a battery voltage as charge, 0..100 % */
int gp_app_ordinal(int block);                                  /* 1.. among several of its menu, 0 if the only */
int gp_app_fits(int block, int model);                          /* the chain with it stays within the DSP */
void gp_app_view(int32_t out[GP_PLACES]);                       /* the chain as shown, a picked block moved */
