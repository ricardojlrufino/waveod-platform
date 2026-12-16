/*
 * Moves a factory effect module away from the windows it was linked for, so that one menu can run more than once.
 *
 * The modules are pre-linked, with no relocation table. Every address they hold falls in one of their menu's three
 * windows (code, with the state it keeps after it; OCRAM; SDRAM), as a 32-bit word or as a movw / movt pair: what
 * falls there is moved, everything else is left alone. tools/gp150/check_reloc.py proves it on the whole library of
 * V1.1.1: each model, moved, gives the same output bit by bit and touches nothing outside its new windows.
 */
#pragma once

#include <stdint.h>

struct reloc_region { uint32_t from, size, to; };      /* size 0 = the module has no such window */

#define RELOC_REGIONS 3

/* Follows the code of `src`, linked at `base`, from its two entry points (Thumb addresses) and from the functions whose
   addresses it finds, so that the next two know instructions from data: an instruction can look like an address of the
   windows (strd r0, r0, [r2, #12] is 0x0003e9c2, in PRE's). First, for each module. -1: larger than the tables */
int reloc_follow(const void *src, uint32_t len, uint32_t base, uint32_t init, uint32_t process);
/* 32-bit words, 4-aligned from the start, that are no instruction: src into dst */
void reloc_words(void *dst, const void *src, uint32_t len, const struct reloc_region r[RELOC_REGIONS]);
/* movw / movt pairs of Thumb code: src is the module as linked, dst a copy of it already changed by reloc_words.
   A movt takes the movw right before it and those that branch to it (the two sides of an "if"). -1: two of those
   can no longer share it (the new window straddles a 64 KB boundary between them), or the module is larger than the
   tables; it is not to be run there */
int reloc_movs(void *dst, const void *src, uint32_t len, const struct reloc_region r[RELOC_REGIONS]);
