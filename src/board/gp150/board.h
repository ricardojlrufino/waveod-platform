/* GP-150 board interfaces of the minimal firmware. */
#pragma once

#include <stdint.h>

#include "board/gp150/bt_link.h"

/* audio.c */
int audio_start(void);              /* codec writes that failed: ADC count | DAC count << 8 */
void audio_stop(void);              /* outputs muted, before a restart */
uint32_t audio_blocks(void);
void audio_mute(int on);            /* faded */
void audio_set_mono(int on);        /* output R a copy of L, the outside inputs too */
int audio_outputs_poll(void);               /* every 10 ms; 1 = the analog outputs are released */
void audio_set_volume(uint32_t v);          /* 0..255, the VOL knob; reached in small steps */
void audio_loop_insert(float *io, int frames, float mix);   /* the USB Loop block: send, then the return in its place */
void audio_peaks(float *in, float *out);    /* since the last call, 1.0 = full scale of the converters */

/* keys.c: bit set = pressed; bits as in the original app (docs/gp150/port_notes.md) */
#define KEY_BT   (1u << 1)
#define KEY_GLOBAL (1u << 2)
#define KEY_SAVE (1u << 3)
#define KEY_EDIT (1u << 4)
#define KEY_BACK (1u << 5)
#define KEY_FS_A (1u << 8)
#define KEY_FS_B (1u << 9)
#define KEY_PARA (1u << 10)
uint32_t keys_read(void);
void leds_set(int fs_a, int fs_b);

/* usb.c: the MIDI port */
void usb_start(void);
void usb_stop(void);
/* midi_in.c: call from the main loop; what the computer asked for, bits */
enum midi_asked { MIDI_UPDATE = 1, MIDI_PRESETS = 2, MIDI_SLOTS = 4 };
int midi_poll(void);
void midi_trs_poll(void);              /* control and program changes from the jack's MIDI IN */

/* bt.c: the Bluetooth SoC; after audio_start (eDMA) */
void bt_init(void);
void bt_want(int on);
void bt_poll(void);                 /* from the main loop */
enum bt_state bt_state(void);
void bt_suite_poll(struct bt_link *link);  /* bt_suite.c: from bt_poll */
int bt_cc(int *cc, int *value);     /* the next control change received over BLE; 0 = none */

/* controls.c: the VOL knob and the encoders */
#define ENCODERS 4
void controls_init(void);
uint32_t controls_volume(void);
void controls_pedal_enable(int on);
int controls_battery_mv(void);
int controls_pedal(void);              /* 0..127, -1 = off or nothing read yet */
int controls_turned(int e);

/* lcd.c: 320 x 240, colours in RGB565 */
void lcd_init(void);                /* panel reset and set up, display still off; after audio_start (eDMA) */
void lcd_on(void);                  /* display and backlight on */
void lcd_backlight(uint32_t percent);       /* of the original's brightness 100; after lcd_on */
void lcd_send(int x, int y, int w, int h, const uint16_t *pixels);     /* column by column, by DMA */
void lcd_wait(void);                /* until what lcd_send sent is in the panel */

/* display.c: LVGL and the screen (ui/gp150) */
void display_init(void);
uint32_t display_draw(int whole);   /* what changed, or all of it; microseconds until the panel had the last pixel */

/* fx.c: the factory effects in series; names, parameters and order are gp_fx_* (ui/gp150/gp_model.h) */
#define FX_COUNT  4
#define FX_FRAMES 64
/* the models found, with the installed ones or without, FPU mode set: before the audio starts */
void fx_setup(int installed);
void fx_process(float *io, float *aux);
/* the entry of a model of a menu, 0 past the last; how many there are, whether this one is the user's */
const uint8_t *fx_entry(int menu, int index, int *count, int *installed);
uint32_t fx_load_percent(void);     /* worst block since the last call */
