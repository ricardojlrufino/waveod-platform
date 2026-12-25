/*
 * waveOD GP-150 as a Linux process (armhf, the wavebox): the pedal's effect loader, presets and editor protocol as
 * they are, with ALSA for the converters, a file for the flash, a serial port for Bluetooth and no screen.
 */
#pragma once

#include <stdint.h>

/* memory.c: the pedal's addresses the effect modules are linked for, with the library (DIR/library.bin) and the
   cabinets (DIR/cabs.bin) where the flash has them */
void memory_init(const char *dir);

/* flash.c: the preset store and the VFX slots in a file */
void flash_open(const char *path);
uint32_t flash_written_at(void);                /* time_ms of the last write, 0 = none */

/* audio.c: the block of 64 in a real-time thread. card 0 = no sound card: blocks of silence, on the clock */
struct audio_options { const char *card; int in, out_l, out_r, periods, cpu, rt; float in_gain, out_gain;
                       const char *outcard; int outfill;      /* outcard 0 = the same card */
                       const char *avcard;                    /* avcard: the same sound also on this card, 0 = not */
                       float av_gain; };                      /* of that sound, or of the outcard's: the AV is quiet */
void audio_open(const struct audio_options *o);
void audio_begin(void);
void audio_end(void);
void audio_late(void);                          /* prints a late block, if there was one */
void audio_report(void);                        /* blocks, xruns, the worst block, to stdout */
void audio_mute(int on);
void audio_gains(float *in, float *out);        /* the input and output gains, as they are now */
void audio_set_gains(float in, float out);
void audio_cards(const char **in, const char **out);   /* by name; out 0 = the same card; both 0 = no card */
int audio_card_up(void);                        /* the card is open and playing, not gone or waited for */
int audio_plugging(void);                       /* waveboxctl plug is changing the card now (about 10 s) */
/* the card and channels (0-based) change in place, between two blocks: no restart, the panel stays up. 0 = refused */
int audio_switch(const char *card, int in, int out_l, int out_r);
void audio_headroom(float *in, float *out);     /* peaks since the last call: what the card sent, before the gains; what goes out,
                                                   before it is cut at 1.0 (so above 1.0 = it was cut) */
unsigned audio_rate(void);                      /* its rate while it is up: 48000, or 44100 (converted); 0 = no card */
/* returns once the block being processed, if any, is done: what was taken out of the chain before the call is not
   touched by the audio after it */
void audio_sync(void);
uint32_t audio_blocks(void);
uint32_t audio_xruns(void);                     /* since start */
uint32_t audio_cpu(void);       /* the longest block since the last call, % of its time */

/* link.c: the panel over a serial port, as board/gp150/bt_link.h's editor channel */
void panel_open(const char *tty, int baud);
void panel_poll(uint32_t now_ms);

/* settings.c: the panel's settings screen (gains, volumes, network, disk, about), asked in text lines "#cfg ..." */
void settings_init(const char *conf, const char *nam_dir);
int settings_line(const char *line, char *reply, int size);     /* the answer to send, its length; 0 = not for it */
void settings_reload_card(void);                /* SIGHUP: CARD, IN and OUT of wavebox.conf again, in place (audio_switch) */

/* nam_block.c: each DIR/x.nam as a model of the AMP menu */
#define NAM_MENU 4
void nam_scan(const char *dir);
const uint8_t *nam_entry(int i);                /* a library entry (tools/gp150/core/library.py), 0 past the last */
int nam_is(const uint8_t *entry);
int nam_load(int block, const uint8_t *entry);  /* 0 = it did not load */
void nam_unload(int block);
void nam_report(void);
int nam_delay(int block);                       /* wavebox: blocks its result comes late by (A2 Full) */
void nam_keep_lite(int block, int on);          /* wavebox: this one does not play Full now */
void nam_process(int block, float *io, const float *knobs, int enabled);

/* ir.c: each DIR/NN-name.wav (48 kHz, mono or the first channel) as a model of the CAB menu, after the factory's
   cabinets; NN = 1..20, the pedal's "User IR NN", which the original's presets name */
#define CAB_MENU 6
void ir_scan(const char *dir);
/* the entries the computer lists them by: like the CAB engine's (cab: its library entry), with their id and name */
void ir_describe(const uint8_t *cab);
int ir_count(void);
const uint8_t *ir_entry(int i);
const char *ir_name(int i);
int ir_slot(int i);                             /* NN */
uint32_t ir_word(int i);                        /* what CAB IR's Init takes: the response starts 4 bytes after */

/* ir_conv.c (wavebox, WAVEOD_A64): the factory's cabinets and the IRs ir.c read, through engine/cabir.h, as the models of
   the CAB menu: the factory's first, in their order */
int ir_factory_count(void);
const char *ir_factory_name(int i);
uint32_t ir_factory_id(int i);
const int32_t *ir_factory_samples(int i);
const int32_t *ir_samples(int i);               /* ir.c: the response of IR i */
void irc_setup(void);                           /* after ir_scan: the entries */
const uint8_t *irc_entry(int i);                /* 0 past the last */
int irc_is(const uint8_t *entry);
int irc_load(int block, const uint8_t *entry);  /* 0 = it did not load */
void irc_unload(int block);
void irc_process(int block, float *io, const float *knobs, int enabled);
