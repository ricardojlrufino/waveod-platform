/*
 * An extended host: a build of waveod on a machine with more than the pedal has (-DWAVEOD_EXT_HOST), with a sample rate
 * chosen at run time, effects installed while it runs, files beside the pedal's items and editor messages for them.
 * waveod calls what is below, and the host implements it (ext_stock_id excepted). The host also defines
 * EXT_STOCK_BLOCKS, a header of STOCK(id, block) lines: the blocks ported from the original's effects (engine/blocks.c).
 */
#pragma once

#include <stdint.h>

struct wvfx_desc;

/* 44100 or 48000: AUDIO_RATE (platform/audio.h) and the length of the responses (fw/ir_store.h) */
extern int ext_rate;

/* the installed effects, blocks after waveod's own (engine/blocks.c) */
int ext_vfx_count(void);
const struct wvfx_desc *ext_vfx_block(int i);
int ext_vfx_imported(uint32_t id);              /* this block id came with a .vfx the editor sent */

/* the id of the block ported from the original's effect `id`, `id` itself if there is none (engine/blocks.c) */
uint32_t ext_stock_id(uint32_t id);

/* the host's files: items of MENU_CAB, MENU_IR and MENU_CLONE after the pedal's own (fw/catalog.c) */
int ext_media_count(int menu);                  /* 0 for another menu */
/* item i of a menu: its id, its name (up to `size` - 1 characters); 0 = there is one */
int ext_media_item(int menu, int i, uint32_t *id, char *name, unsigned size);
uint32_t ext_media_offset(int menu, int i);     /* where its data is, as a flash offset; 0 = none */

/* the editor's messages (editor/wv_msgs.c). A .vfx file in parts from offset 0: 0 = ok so far, else why not */
const char *ext_vfx_part(uint32_t total, uint32_t offset, const uint8_t *data, uint32_t n);
/* TONE3000: a flow begins (ir: its downloads are IRs), a model is fetched, cancel, the last state (a line of JSON) */
const char *ext_t3k_begin(int ir);              /* 0 = started, else why not */
const char *ext_t3k_fetch(uint32_t model);
void ext_t3k_cancel(void);
const char *ext_t3k_state(uint32_t *len);
/* the VFX marketplace: a command answered with `seq` (0 = sent, else why not) and the last answer, a line of JSON */
const char *ext_market_command(const char *command, uint32_t seq);
const char *ext_market_state(uint32_t *len);
/* what the host itself offers (its sound card, its files): a command run at once, which it may write over. 0 and the
   answer, a line of JSON that stays until the next command, or why not */
const char *ext_host_command(char *command, const char **answer, uint32_t *len);
