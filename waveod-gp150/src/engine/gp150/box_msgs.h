/*
 * waveod's editor protocol on the GP-150's engine (the pedal's and the box's): the group 0xF messages of editor/wv_msgs.c that
 * the engine can answer, in the same wire (editor/link.c: SysEx packets, LZO) and the same formats (fw/wv_preset.h), so that
 * the web editor (wavebox-web) talks to it as to the QME-200. What the engine has no counterpart of is left unanswered.
 *
 *   0x1F000001 info, 02 list, 03 get, 04 put, 05 load, 06 move, 07 copy, 29 erase     as wv_msgs.c (erase: the place holds nothing
 *   stored from then on, so the first ones show the factory's preset again)
 *   0x1F000008 describe: the control table of any preset, and the blocks with the names and ranges of their parameters for the one in
 *   play only (the effects loaded know them): a stored preset's count is 0
 *   0x1F000030 vfx info {}                          -> the answer to the specification's 0x1003 (vfx.h: vfx_info), the slots
 *   0x1F000031 vfx about {u32 block, u32 index}     -> {u8 block, u8 flags (1 installed, 2 whole catalogue), u16 index, u16
 *                                                       count, u16 0, then the effect: its identifier on (vfx_about)}
 *   0x1F000032 vfx write {u32 slot, container}     -> {u32 slot, i32 status (enum vfx_status; 0 stored)}; slots from 1,
 *                                                       a container up to 7980 bytes, or one part of a larger one
 *   0x1F000033 vfx reload {}                        -> {i32 0}; then the effects written are listed (the box: in place,
 *                                                       the audio goes on; the pedal restarts); a new version of one listed
 *                                                       replaces it in the blocks that run it
 *
 *   0x1F000015 rig, 16 block, 17 catalog, 18 edit: the chain as the engine holds it, in the formats of editor/wv_rig_msgs.c. A slot is
 *   one of the 12 blocks, a cell one of the 12 places, a menu one of the 12 kinds, a catalog item a model of the menu. edit does PARAM,
 *   ON, PLACE, MOVE, INSERT, REMOVE, REPLACE, ROUTE, JOINT, SCENE (and SCENE_PICK), NAME and SAVE (the others: -21); rig's gen moves with anything the chain
 *   screen shows. Scene names, lanes, are not the engine's; VOL is the Volume of the VOL block. The catalog answers carry, after the items (an older reader
 *   stops there), u8 1 and per item {u8 DSP cost, u8 parameters, per parameter {u8 knob (its place), u8 sync (0x1N follows the tempo
 *   while parameter N is on, 0x2M is that switch), f32 min, max, step, default, text name}}, at most 3000 bytes a page: what the
 *   panel (wavebox/panel/src/pedal_box.c) needs before an effect is in the chain. The panel's serial line carries this same SysEx stream
 *   in frames marked 0xF1 (platform/linux/link.c).
 *
 *   The pedal only: 0x14000000..3 user IRs and 0x18000000..3, 0x1F000010 NAM captures as editor/media_msgs.c and wv_msgs.c, on
 *   the slots of ui/gp150/gp_slots.h (an IR is 2048 samples at 48 kHz); 0x1F000000 flash answers for the user IR file system only.
 *
 * info's byte 11 says what answers: 0 the QME-200's engine, 1 the GP-150's (this file).
 */
#pragma once

#include <stdint.h>

#define BOX_PROTOCOL 24                 /* wv_msgs.c's PROTOCOL: the numbering is shared; byte 11 of info tells the engine */

#define CMD_BOX_VFX_INFO    0x1F000030u
#define CMD_BOX_VFX_ABOUT   0x1F000031u
#define CMD_BOX_VFX_WRITE   0x1F000032u
#define CMD_BOX_VFX_RELOAD  0x1F000033u

void box_msgs_init(void);
/* the bytes the transport received (SysEx), and what is queued to send: from the main loop */
void box_msgs_feed(const uint8_t *buf, int n);
void box_msgs_poll(void);
/* 1 once after a user IR or a capture was written or renamed: the main loop rebuilds the lists (gp_fx_slots_changed) */
int box_msgs_slots_changed(void);
/* 1 once the computer asked to list the effects again: the main loop does it, then calls box_msgs_reloaded */
int box_msgs_reload(void);
void box_msgs_reloaded(void);
