/* waveod-desktop: what its platform files share. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* the flash (flash.c): an 8 MB file laid out like the pedal's; 0 = ok. A new store is made for `rate` (44100 or
   48000, 0 = 48000); an old one keeps the rate it was made for, and another `rate` is refused. Sets desktop_rate */
int desktop_flash_open(const char *path, int rate);
/* a preset of the GP-150 (.prst) into preset `index`; 0 = written (gp150_prst.c) */
struct rig;
int desktop_gp150_import(struct rig *r, const char *path, int index);
/* the factory presets of the original's firmware file into the store; 0 = ok */
int desktop_flash_factory(const char *path);
/* the id of the block ported from the original's effect `id` (engine/blocks.c); `id` itself if there is none */
uint32_t desktop_stock_id(uint32_t id);

/* the sound devices (audio.c), one to record from and one to play to, each an ALSA card's name, "pcm:DEVICE",
   "pulse:NAME" (a sound server's) or "" = none (without either, the engine still runs, paced by the clock); the channel
   the guitar is on and the first of the output's two, from 0 (out_mono: that one channel, both sides mixed); linear
   gains; periods of 64 frames of buffer */
struct desktop_audio {
    char card[200], out_card[200];
    int in, out, out_mono, periods;
    float in_gain, out_gain;
};
#define DESKTOP_CHANNELS_MAX 32
#define DESKTOP_PERIODS_MIN 2
#define DESKTOP_PERIODS_MAX 16
void desktop_audio_options(const struct desktop_audio *o);
void desktop_audio_current(struct desktop_audio *o);
/* new options while running: the gains at once, anything else opens the card again. When it cannot be opened the engine
   runs on without a card and desktop_audio_error says why */
void desktop_audio_apply(const struct desktop_audio *o);
void desktop_audio_end(void);
/* 1 = close the devices and leave them free (the engine and the editor go on), 0 = open them again */
void desktop_audio_stop(int stop);
int desktop_audio_stopped(void);
/* the devices opened again (cards changed); absent: one of them is not there, and this is said instead */
void desktop_audio_reopen(const char *absent);
int desktop_audio_gone(void);                   /* a stream says its card was pulled out; cleared by asking */
/* from the main loop: the cards plugged in and out (watch.c); changes: counts what there is to list again */
void desktop_watch(uint32_t now_ms);
unsigned desktop_cards_changes(void);
int desktop_audio_playing(void);                /* a device is open and the thread runs */
const char *desktop_audio_error(void);          /* "" = none */
int desktop_audio_running(void);                /* 0 = the card stopped (unplugged) */
/* the channels of the devices as last opened or chosen (2 when that is not known: a sound server's, or none open) */
void desktop_audio_channels(int *in, int *out);
/* each input channel's peak since the last call of the same `who` (0 the window, 1 the log); how many channels */
int desktop_audio_channel_peaks(int who, float peaks[DESKTOP_CHANNELS_MAX]);
/* since the last call: the input's and output's peaks (1.0 = full scale), the worst block in microseconds */
void desktop_audio_levels(float *in, float *out, float *worst_us);

/* what there is to record from (output 0) or play to (1), "None" (id "") and the system's default first; how many */
#define DESKTOP_CARDS_MAX 16
struct desktop_card { char id[200], name[120]; };
int desktop_cards(int output, struct desktop_card *list, int max);
/* the options kept in `file` over `o` and the web editor's address over `editor`, each left as it is when the file
   does not have it (audio_settings.c) */
#define DESKTOP_URL 256
void desktop_settings_load(const char *file, struct desktop_audio *o, char editor[DESKTOP_URL]);
/* out_card from a card that names both ("pulse:OUTPUT,INPUT", or one card's name) */
void desktop_settings_split(struct desktop_audio *o);
void desktop_settings_save(const char *file, const struct desktop_audio *o, const char *editor);

/* the web editor's files over HTTP on 127.0.0.1:port (web.c); 0 = ok */
int desktop_web_start(const char *dir, int port);

/* the window (window.c): the audio settings, kept in `file`, and a button for the web editor at `editor`; 0 = open,
   -1 = there is no display. poll: from the main loop, 0 = the window was closed */
int desktop_window_open(const char *file, const char *editor, const char *page);
int desktop_window_poll(void);
void desktop_window_fail(const char *text);     /* said in a dialog, closed by the user */

/* the VFX (vfx.c): the builds for vfx-x86_64 of the .vfx files in `dir`, as blocks after the built-in ones */
struct wvfx_desc;
void desktop_vfx_scan(const char *dir);        /* and its imported/ */
int desktop_vfx_imported(uint32_t id);
/* a .vfx file (0 after it) as it would load, without loading it: 0 and its block id, or why not. One with the id of an imported
   effect is that effect again */
const char *desktop_vfx_try(const char *file, size_t size, uint32_t *id);
void desktop_vfx_clear(void);                   /* unloaded: the engine must not be running */
/* the block's id of the effect with the GP-150's id `id` in rig menu `menu` */
uint32_t desktop_vfx_id(int menu, uint32_t id);
int desktop_vfx_count(void);
const struct wvfx_desc *desktop_vfx_block(int i);
