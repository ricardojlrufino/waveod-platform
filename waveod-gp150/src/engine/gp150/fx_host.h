/*
 * What the engine (fx.c) asks of a Linux host (-DWAVEOD_LINUX) beside the audio (fx.h): captures and user IRs of its own,
 * in the NS / AMP and CAB menus, and C ports of factory effects, run instead of their modules.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* each .nam of the host as a model of the AMP menu */
#define NAM_MENU 4
void nam_scan(const char *dir);
const uint8_t *nam_entry(int i);                /* a library entry (tools/gp150/core/library.py), 0 past the last */
int nam_is(const uint8_t *entry);
int nam_load(int block, const uint8_t *entry);  /* 0 = it did not load */
void nam_unload(int block);
void nam_report(void);
int nam_delay(int block);                       /* blocks its result comes late by (A2 Full) */
void nam_keep_lite(int block, int on);          /* this one does not play Full now */
void nam_process(int block, float *io, const float *knobs, int enabled);

/* each user IR of the host as a model of the CAB menu, after the factory's cabinets; NN = 1..20, the pedal's
   "User IR NN", which the original's presets name */
#define CAB_MENU 6
void ir_scan(const char *dir);
/* the entries the computer lists them by: like the CAB engine's (cab: its library entry), with their id and name */
void ir_describe(const uint8_t *cab);
int ir_count(void);
const uint8_t *ir_entry(int i);
const char *ir_name(int i);
int ir_slot(int i);                             /* NN */
uint32_t ir_word(int i);                        /* what CAB IR's Init takes: the response starts 4 bytes after */

/* a factory effect in C (48 kHz), giving its module's output bit for bit */
#define GP150_FRAMES 64

struct gp150_fx {
    uint32_t id;                                /* the preset id */
    const char *name;
    size_t size;                                /* of the state */
    void (*init)(void *state, const float *knobs);
    /* io: interleaved stereo, in place, up to GP150_FRAMES */
    void (*process)(void *state, float *io, int frames, const float *knobs, int enabled);
};

extern const struct gp150_fx *const gp150_ports[];
extern const int gp150_port_count;
#define GP150_PORTS gp150_port_count
