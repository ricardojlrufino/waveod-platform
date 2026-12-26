/*
 * What opens the sound devices for audio.c: ALSA (audio_alsa.c), miniaudio (audio_mini.c) or ASIO
 * (windows/audio_asio.cpp). A device is named by a text of
 * its own kind ("pcm:default" is the system's in all of them); "" = none.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "desktop.h"

/* one block of the engine: every channel of the input (0 = no input), every channel of the output. The output's channels
   that are not chosen are left alone: the buffer comes with zeros in them */
typedef void (*audio_dev_block)(const int32_t *in, int32_t *out);

struct audio_dev {
    /* every channel a device has, so any of them can be chosen; 2 when it does not say, for none and for a shared one */
    int (*channels)(const char *card, int output);
    /* opens the devices of `o` (one of them at least), says how many channels each takes in *ins and *outs, and starts them.
       `first` runs once on the engine's thread, before its first block. 0 = ok, else `why` says so; `why` is kept, for what
       goes wrong later, and emptied when it goes on */
    int (*open)(const struct desktop_audio *o, int *ins, int *outs, audio_dev_block block, void (*first)(void), char *why,
                size_t size);
    void (*close)(void);
    int (*lost)(void);                          /* a device ended by itself (pulled out); cleared by asking */
    uint32_t (*late)(void);                     /* the times the sound broke, since the program began */
    int (*cards)(int output, struct desktop_card *list, int max);       /* desktop_cards */
    void (*names)(char *out, size_t size);      /* the cards there are, in a text that changes with them: cheap */
    void (*panel)(void);                        /* the driver's own settings window; 0 = there is none */
};

extern const struct audio_dev audio_alsa, audio_mini, audio_asio;
