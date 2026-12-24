/* waveod-desktop: what its platform files share. */
#pragma once

#include <stdint.h>

/* the flash (flash.c): an 8 MB file laid out like the pedal's; 0 = ok */
int desktop_flash_open(const char *path);

/* the sound card (audio.c): the ALSA name, 0 = none (the engine still runs, paced by the clock); the input channel the
   guitar is on, from 0; linear gains; periods of 64 frames of buffer */
struct desktop_audio {
    const char *card;
    int in, periods;
    float in_gain, out_gain;
};
void desktop_audio_options(const struct desktop_audio *o);
void desktop_audio_end(void);

/* the VFX (vfx.c): the builds for vfx-x86_64 of the .vfx files in `dir`, as blocks after the built-in ones */
struct wvfx_desc;
void desktop_vfx_scan(const char *dir);
int desktop_vfx_count(void);
const struct wvfx_desc *desktop_vfx_block(int i);
