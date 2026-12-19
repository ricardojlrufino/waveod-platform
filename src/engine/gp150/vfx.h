/*
 * VFX: effects installed by the user, in slots of the flash. The container, its parts and the commands are those of the
 * VFX specification (vfx-guitar-plugin-spec, spec/06 and 08), target gp150, ABI 1, so what installs them into the
 * original's VFX firmware installs them here. suite.c carries the commands, fx.c lists the effects with the factory's.
 * What is particular to waveod: docs/gp150/vfx.md.
 *
 * What is written shows up at the next start (vfx_init), or at vfx_refresh: new effects, and newer versions of those listed.
 */
#pragma once

#include <stdint.h>

#define VFX_AT      0xd80000u           /* after the presets (gp_presets.h); the original leaves it erased */
#define VFX_SLOTS   150
#define VFX_SLOT    0x2000u
#define VFX_ROOM    7980u               /* the largest container or part of a slot, as the specification's target */
#define VFX_PARTS   8
#define VFX_WHOLE   32000u              /* the largest container put together from parts */
#define VFX_END     (VFX_AT + VFX_SLOTS * VFX_SLOT)
#define VFX_BLOCKS  9                   /* the specification's, 0 = gate ... 8 = reverb */
#define VFX_INFO    (24 + 40 * VFX_SLOTS)
#define VFX_ABOUT   1024                /* room enough for vfx_about */

enum vfx_status { VFX_STORED, VFX_NO_SLOT, VFX_TOO_LARGE, VFX_FORMAT, VFX_CRC, VFX_TARGET, VFX_BLOCK, VFX_FAILED,
                  VFX_RECORD };

#ifdef VFX_NATIVE
/* a record of the target vfx-arm64 that can be loaded, for this identifier and block (enum vfx_block): the host's (a64_fx.c) */
int vfx_native_check(const uint8_t *record, uint32_t len, uint32_t id, int block);
/* the slots also take containers of the target gp150 (what the shop has for most effects): vfx_init turns each into the
   container of vfx-arm64 with this (a64_fx.c: tools/wavebox/a64convert.py, kept in a cache). The length of the container
   written to `out` (at most `room`), 0 when the effect cannot be converted: it is then left out */
int vfx_native_convert(const uint8_t *container, uint32_t len, uint8_t *out, uint32_t room);
#endif

/* before the effects are listed; the flash readable. `load` 0: the slots are read, no effect is taken from them */
void vfx_init(int load);
void vfx_refresh(void);                 /* read the slots again: effects installed since vfx_init are added (the others stay put); one
                                           installed again with another content is added as the newer version of the one listed */
int vfx_count(void);                    /* effects ready to be loaded; two with the same menu and id only as a version and its newer */
int vfx_older(int i);                   /* the effect that i is the newer version of, or -1 (only after vfx_refresh) */
const uint8_t *vfx_entry(int i, int *menu);    /* as in the library (tools/gp150/core/library.py), 4-aligned, in RAM */
int vfx_menu(int block);                /* the menu of one of the specification's blocks, or -1 */
int vfx_write(int slot, const uint8_t *container, int len);      /* enum vfx_status; slots from 1 */
void vfx_info(uint8_t out[VFX_INFO]);   /* the answer to 0x1003 */
/* an entry as the answer to 0x1001 has it, from its identifier on; the length */
int vfx_about(const uint8_t *entry, int block, uint8_t out[VFX_ABOUT]);
