/*
 * waveod's editor protocol on the GP-150's engine (the pedal's and the box's): the group 0xF messages of editor/wv_msgs.c that
 * the engine can answer, in the same wire (editor/link.c: SysEx packets, LZO) and the same formats (fw/wv_preset.h), so that
 * waveod Studio (studio-web) talks to it as to the QME-200. What the engine has no counterpart of is left unanswered.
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
/* 1 once the computer asked to list the effects again: the main loop does it, then calls box_msgs_reloaded */
int box_msgs_reload(void);
void box_msgs_reloaded(void);
