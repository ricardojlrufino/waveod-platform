/*
 * A preset of the GP-150 (.prst, as its editor saves it) into the rig's store: the chain in its order, each block with
 * the .vfx effect of the same GP-150 id, the cabinet or the user IR of its CAB. What is not here (SnapTone, an effect
 * without its .vfx) is said and left out. tools/wavebox/preset-converter.py does the same for the box.
 */
#include <stdio.h>
#include <string.h>
#include "desktop.h"
#include "engine/blocks.h"
#include "fw/bytes.h"
#include "fw/ir_store.h"
#include "fw/library.h"
#include "fw/presets.h"
#include "fw/wv_preset.h"
#include "model/rig.h"

#define SIZE    1128u
#define BLOCKS  12
#define KNOBS   15
#define NONE    0x06000003u             /* the GP-150's "None", and the only effect of its VOL */
enum { GP_CAB = 6, GP_VOL = 11 };
enum { T_NAME = 1, T_MAIN = 3, T_SLOT = 4, T_QK = 5 };     /* fw/wv_preset.c */

static const char *const names[BLOCKS] = { "PRE", "WAH", "DST", "NS", "AMP", "NR", "CAB", "EQ", "MOD", "DLY", "RVB", "VOL" };
static const int menus[BLOCKS] = { MENU_FX, MENU_WAH, MENU_DRV, -1, MENU_AMP, MENU_DYN, MENU_CAB, MENU_EQ, MENU_MOD,
                                   MENU_DLY, MENU_RVB, MENU_VOL };

static uint8_t *chunk(uint8_t *at, int tag, const uint8_t *data, unsigned len)
{
    at[0] = (uint8_t)tag;
    at[1] = (uint8_t)len;
    at[2] = (uint8_t)(len >> 8);
    memcpy(at + 3, data, len);
    return at + 3 + len;
}

int desktop_gp150_import(struct rig *r, const char *path, int index)
{
    static uint8_t d[SIZE + 1], record[WVP_MAX];
    static struct preset p;
    FILE *f = fopen(path, "rb");
    size_t got = f ? fread(d, 1, sizeof d, f) : 0;
    if (f)
        fclose(f);
    if (got != SIZE || rd32(d) != 0x04643011u) {
        fprintf(stderr, "%s: not a GP-150 .prst\n", path);
        return -1;
    }
    const uint8_t *chain = d + 0x78;
    unsigned seen = 0;
    for (int k = 0; k < BLOCKS; k++)
        seen |= chain[k] < BLOCKS ? 1u << chain[k] : 0;
    if (seen != (1u << BLOCKS) - 1) {
        fprintf(stderr, "%s: not a chain of the 12 blocks\n", path);
        return -1;
    }

    uint8_t *at = record, body[10 + 4 * KNOBS];
    memcpy(at, "WP\x01", 4);
    at += 4;
    char name[17] = "";
    memcpy(name, d + 0x2c, 16);
    for (char *c = name; *c; c++)
        if (*c < 0x20 || *c > 0x7e)
            *c = '?';
    at = chunk(at, T_NAME, (const uint8_t *)name, (unsigned)strlen(name));
    uint8_t main_[7 + BLOCKS] = { d[0x26], 0, d[0x24], d[0x25], 0, 0, BLOCKS };
    memcpy(main_ + 7, chain, BLOCKS);
    at = chunk(at, T_MAIN, main_, sizeof main_);

    int selected = -1, lost = 0;
    char off[160] = "";
    for (int k = 0; k < BLOCKS; k++) {
        int b = chain[k], menu = menus[b];
        const uint8_t *s = d + 0x84 + 0x44 * b;
        int on = rd32(s) != 0;
        uint32_t effect = rd32(s + 4), id = 0;
        float knobs[KNOBS];
        memcpy(knobs, s + 8, sizeof knobs);
        if (b == GP_VOL) {
            id = desktop_stock_id(NONE);                /* waveod's Volume */
        } else if (effect == NONE) {
            continue;
        } else if (b == GP_CAB) {
            float volume = knobs[1], low = knobs[5], high = knobs[6];
            memset(knobs, 0, sizeof knobs);             /* the rest is of waveod's virtual mic: neutral */
            knobs[1] = volume, knobs[5] = low, knobs[6] = high;
            if (effect >> 24 == 0x0a) {                 /* 0x0a100000 + n: user IR n + 1 */
                menu = MENU_IR;
                id = 0x0a000000u + (effect & 0xffu);
            } else {
                id = effect;
            }
        } else if (menu >= 0) {
            id = desktop_vfx_id(menu, effect);
            if (blocks_find(menu, id) < 0)
                id = 0;
        }
        if (menu == MENU_IR && on && !ir_user_data((int)(effect & 0xffu))) {
            size_t n = strlen(off);                     /* an empty slot plays silence: off until the IR is sent */
            snprintf(off + n, sizeof off - n, " User IR %u is empty (off)", (unsigned)(effect & 0xffu) + 1);
            lost++;
            on = 0;
        }
        if (!id) {
            if (on) {
                size_t n = strlen(off);
                snprintf(off + n, sizeof off - n, " %s(0x%08x)", names[b], (unsigned)effect);
                lost++;
            }
            continue;
        }
        body[0] = (uint8_t)b;                           /* the slot is the block's number */
        body[1] = (uint8_t)on;
        body[2] = (uint8_t)menu;
        body[3] = body[4] = 0;                          /* the index: found by the id */
        for (int i = 0; i < 4; i++)
            body[5 + i] = (uint8_t)(id >> 8 * i);
        body[9] = KNOBS;
        memcpy(body + 10, knobs, sizeof knobs);
        at = chunk(at, T_SLOT, body, sizeof body);
        if (on && selected < 0)
            selected = b;
    }
    if (selected < 0)
        selected = 2;
    const uint8_t quick[6] = { (uint8_t)selected, (uint8_t)selected, (uint8_t)selected, 0, 1, 2 };
    at = chunk(at, T_QK, quick, sizeof quick);

    if (wvp_decode(record, (unsigned)(at - record), &p) || presets_store(&r->src, index, &p)) {
        fprintf(stderr, "%s: not stored\n", path);
        return -1;
    }
    printf("import: %s -> preset %d \"%s\"%s%s\n", path, index + 1, name, lost ? ", left out:" : "", off);
    return 0;
}
