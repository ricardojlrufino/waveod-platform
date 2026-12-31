/* waveod-desktop: what its platform files share; what waveod calls in them is platform/ext_host.h. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "platform/ext_host.h"

/* the flash (flash.c): an 8 MB file laid out like the pedal's; 0 = ok. A new store is made for `rate` (44100 or
   48000, 0 = 48000); an old one keeps the rate it was made for, and another `rate` is refused. Sets ext_rate */
int desktop_flash_open(const char *path, int rate);
/* a preset of the GP-150 (.prst) into preset `index`; 0 = written (gp150_prst.c) */
struct rig;
int desktop_gp150_import(struct rig *r, const char *path, int index);
/* the factory presets of the original's firmware file into the store; 0 = ok */
int desktop_flash_factory(const char *path);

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
void desktop_audio_miniaudio(int on);           /* before audio_start: the devices through miniaudio, not ALSA itself */
int desktop_latency_test(void);                 /* the devices' round trip, printed (latency_test.c); 0 = measured */
void desktop_audio_current(struct desktop_audio *o);
/* new options while running: the gains at once, anything else opens the card again. When it cannot be opened the engine
   runs on without a card and desktop_audio_error says why */
void desktop_audio_apply(const struct desktop_audio *o);
void desktop_audio_end(void);
void desktop_audio_panel(void);                 /* the settings window of the driver that is open (ASIO's) */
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
/* each input channel's peak since the last call of the same `who` (0 the web editor, 1 the log); how many channels */
int desktop_audio_channel_peaks(int who, float peaks[DESKTOP_CHANNELS_MAX]);
/* since the last call: the input's and output's peaks (1.0 = full scale), the worst block in microseconds */
void desktop_audio_levels(float *in, float *out, float *worst_us);

/* what there is to record from (output 0) or play to (1), "None" (id "") and the system's default first; how many */
#define DESKTOP_CARDS_MAX 16
struct desktop_card { char id[200], name[120]; };
int desktop_cards(int output, struct desktop_card *list, int max);
void desktop_cards_names(char *out, size_t size);        /* a text that changes when a card comes or goes: cheap */
/* the options kept in `file` over `o`, each left as it is when the file does not have it; one of them by its name there
   (audio_settings.c) */
void desktop_settings_load(const char *file, struct desktop_audio *o);
void desktop_settings_set(struct desktop_audio *o, const char *key, const char *value);
/* out_card from a card that names both ("pulse:OUTPUT,INPUT", or one card's name) */
void desktop_settings_split(struct desktop_audio *o);
/* ASIO records and plays through one driver: what was chosen in `o`, no longer `was`, takes the other side with it */
void desktop_settings_pair(struct desktop_audio *o, const struct desktop_audio *was);
void desktop_settings_save(const char *file, const struct desktop_audio *o);

/* the pedal's MIDI port as a virtual one of this computer (midi_port.c): open 0 = ok; read and write as usb_midi_* */
int desktop_midi_port_open(void);
int desktop_midi_port_ready(void);
int desktop_midi_port_read(uint8_t *buf, int max);
void desktop_midi_port_write(const uint8_t *msg, int len);

/* a control change received, as the pedal takes it (midi_control.c) */
struct globals;
void desktop_midi_control(struct rig *r, struct globals *g, int cc, int value);

/* the web editor's files over HTTP on 127.0.0.1:port (web.c); 0 = ok */
int desktop_web_start(const char *dir, int port);

/* the web editor in a window of the browser that is installed (browser.c), from the main loop; it returns at once.
   accepts: an http(s) address without the characters a shell reads, as WebUI hands it to one; failed: the last one did
   not open, after waiting for it */
#define DESKTOP_URL 256
int desktop_browser_accepts(const char *url);
void desktop_browser_open(const char *url);
int desktop_browser_failed(int wait);

/* the web editor's Audio and files screen (host.c): `file` keeps the audio options; quit: it asked the program to end */
void desktop_host_start(const char *file);
int desktop_host_quit(void);

/* the VFX (vfx.c): the builds for vfx-x86_64 of the .vfx files in `dir`, as blocks after the built-in ones */
void desktop_vfx_scan(const char *dir);        /* and its imported/ */
/* a .vfx file (0 after it) as it would load, without loading it: 0 and its block id, or why not. One with the id of an imported
   effect is that effect again */
const char *desktop_vfx_try(const char *file, size_t size, uint32_t *id);
const char *desktop_vfx_about(int i);          /* what its file says of effect i, JSON not checked, or 0 */
void desktop_vfx_clear(void);                   /* unloaded: the engine must not be running */
/* the block's id of the effect with the GP-150's id `id` in rig menu `menu` */
uint32_t desktop_vfx_id(int menu, uint32_t id);
