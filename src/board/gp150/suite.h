/*
 * The original's editor protocol (the Valeton Suite's), without its transport: what a computer or phone asks for,
 * and what it is told when something changes on the pedal. midi_in.c carries it over USB; the messages are the same
 * over BLE. Formats and the differences from the original: docs/gp150/suite_protocol.md.
 *
 * Main loop only. The preset in use is sent as it plays, not as it is stored (the original sends the stored one).
 */
#pragma once

#include <stdint.h>
#include "engine/gp150/vfx.h"
#include "ui/gp150/gp_app.h"        /* struct gp_route_view */
#include "ui/gp150/gp_model.h"

#define SUITE_PRESETS 200               /* as many as the Suite knows */
#define SUITE_OBJECT  (12 + VFX_INFO)       /* the largest: a list of presets is 4000 bytes */
#define SUITE_ASKED   8                 /* requests waiting */

struct suite {                          /* one for each transport */
    uint8_t object[SUITE_OBJECT];       /* the one being sent */
    int len, at;
    uint8_t seq, part;                  /* its number, 1..127, and its last part's */
    struct { uint16_t tag, index, more; } asked[SUITE_ASKED];
    int nasked;
    int open;                           /* somebody asked something: changes are told */
    /* what the other side knows */
    int preset, changed;
    uint8_t order[GP_MENUS], on[GP_MENUS];
    uint32_t id[GP_MENUS];
    float knob[GP_MENUS][GP_KNOBS];
    int blocks;                         /* it asked for the routing once: it speaks of blocks (the Suite never does) */
    struct gp_route_view route;
};

void suite_close(struct suite *s);      /* nobody there any more */
/* a message without its first 4 bytes (type, CRC, length); 0 = not of this protocol */
int suite_take(struct suite *s, const uint8_t *body, int len);
/* the next part of an object, `max` bytes at most: its length, 0 = nothing to send. `total` is the object's */
int suite_next(struct suite *s, int max, const uint8_t **part, int *total, int *offset);
int suite_about(uint8_t *out, uint32_t block, uint32_t index);   /* an effect of a block's list, as 0x1004 answers it: the length */
void suite_restarted(void);             /* the restart was done without leaving (the box lists the new effects in place) */
int suite_restart(void);                /* a restart was asked for, and the answer is on its way */
