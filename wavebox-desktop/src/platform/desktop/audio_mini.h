/*
 * The sound devices through miniaudio (--audio miniaudio), for audio.c: one to record from and one to play to, each on a
 * callback of its own. The engine's block runs on the input's (the output's when there is no input); what it plays goes
 * through a queue to the output, as the two may be of different systems (ALSA, the sound server) and clocks.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "desktop.h"

/* one block of the engine: every channel of the input (0 = no input), every channel of the output */
typedef void (*mini_block)(const int32_t *in, int32_t *out);

/* opens the devices of `o`, which take *ins and *outs channels, and starts them; 0 = ok, else `why` says so. first: run
   once on the engine's thread before its first block */
int mini_open(const struct desktop_audio *o, int ins, int outs, mini_block block, void (*first)(void), char *why, size_t size);
void mini_close(void);
int mini_lost(void);                            /* a device ended by itself; cleared by asking */
uint32_t mini_late(void);                       /* the times the queue ran empty or over, since the program began */
