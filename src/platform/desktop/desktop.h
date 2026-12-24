/* waveod-desktop: what its platform files share. */
#pragma once

#include <stdint.h>

/* the flash (flash.c): an 8 MB file laid out like the pedal's; 0 = ok */
int desktop_flash_open(const char *path);

/* the sound card (audio.c): the ALSA name, 0 = none (the engine still runs, paced by the clock); the input channel the
   guitar is on, from 0; linear gains; periods of 64 frames of buffer */
struct desktop_audio {
    char card[200];                     /* "" = none; an ALSA card, "pcm:DEVICE" or "pulse:OUTPUT,INPUT" */
    int in, periods;
    float in_gain, out_gain;
};
#define DESKTOP_PERIODS_MIN 2
#define DESKTOP_PERIODS_MAX 16
void desktop_audio_options(const struct desktop_audio *o);
void desktop_audio_current(struct desktop_audio *o);
/* new options while running: the gains at once, anything else opens the card again. When it cannot be opened the engine
   runs on without a card and desktop_audio_error says why */
void desktop_audio_apply(const struct desktop_audio *o);
void desktop_audio_end(void);
const char *desktop_audio_error(void);          /* "" = none */
int desktop_audio_running(void);                /* 0 = the card stopped (unplugged) */
/* since the last call: the input's and output's peaks (1.0 = full scale), the worst block in microseconds */
void desktop_audio_levels(float *in, float *out, float *worst_us);

/* what there is to choose, "No sound card" (id "") and the system's default first; how many */
#define DESKTOP_CARDS_MAX 16
struct desktop_card { char id[200], name[120]; };
int desktop_cards(struct desktop_card *list, int max);
/* the options kept in `file` over `o` and the web editor's address over `editor`, each left as it is when the file
   does not have it (audio_settings.c) */
#define DESKTOP_URL 256
void desktop_settings_load(const char *file, struct desktop_audio *o, char editor[DESKTOP_URL]);
void desktop_settings_save(const char *file, const struct desktop_audio *o, const char *editor);

/* the window (window.c): the audio settings, kept in `file`, and a button for the web editor at `editor`; 0 = open,
   -1 = there is no display. poll: from the main loop, 0 = the window was closed */
int desktop_window_open(const char *file, const char *editor);
int desktop_window_poll(void);

/* the VFX (vfx.c): the builds for vfx-x86_64 of the .vfx files in `dir`, as blocks after the built-in ones */
struct wvfx_desc;
void desktop_vfx_scan(const char *dir);
int desktop_vfx_count(void);
const struct wvfx_desc *desktop_vfx_block(int i);
