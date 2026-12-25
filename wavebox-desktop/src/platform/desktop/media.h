/*
 * The cabinets, user IRs and NAM captures of the folders chosen (storage.c): items of the Cab, User IR and Clone menus
 * after the pedal's own (fw/catalog.c). An item's data is in memory, at flash offsets past the flash (flash.c).
 */
#pragma once

#include <stdint.h>
#include "platform/ext_host.h"    /* the menus' items: ext_media_* */

#define MEDIA_BASE  0x40000000u             /* the "flash offset" of the first blob */
#define MEDIA_STEP  0x4000u

enum media_kind { MEDIA_CAB, MEDIA_IR, MEDIA_NAM, MEDIA_KINDS };

/* every folder read again ("" = none). Frees what was there: the engine must not be running */
void media_scan(const char *cabs, const char *irs, const char *nam);
const uint8_t *media_ptr(uint32_t offset, uint32_t len);
/* the files of the last scan that could not be used */
int media_skipped(enum media_kind kind);
/* what the folder holds now (names, sizes, times), to notice a change */
uint32_t media_signature(uint32_t h, const char *dir, const char *ext);
