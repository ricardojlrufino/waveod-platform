/* GP-150 board interfaces of the minimal firmware. */
#pragma once

#include <stdint.h>

/* audio.c */
int audio_start(void);              /* codec writes that failed: ADC count | DAC count << 8 */
void audio_stop(void);              /* outputs muted, before a restart */
uint32_t audio_blocks(void);
void audio_mute(int on);            /* faded */
int audio_outputs_poll(void);               /* every 10 ms; 1 = the analog outputs are released */
void audio_set_volume(uint32_t v);          /* 0..255, the VOL knob; reached in small steps */
void audio_peaks(float *in, float *out);    /* since the last call, 1.0 = full scale of the converters */

/* keys.c: bit set = pressed; bits as in the original app (fx-studio docs/controles.md) */
#define KEY_BACK (1u << 5)
#define KEY_FS_A (1u << 8)
#define KEY_FS_B (1u << 9)
#define KEY_PARA (1u << 10)
uint32_t keys_read(void);
void leds_set(int fs_a, int fs_b);

/* controls.c: the VOL knob and the encoders */
#define ENCODERS 4
void controls_init(void);
uint32_t controls_volume(void);
int controls_turned(int e);

/* lcd.c: 320 x 240, colours in RGB565 */
void lcd_init(void);                /* panel reset and set up, display still off; after audio_start (eDMA) */
void lcd_on(void);                  /* display and backlight on */
void lcd_send(int x, int y, int w, int h, const uint16_t *pixels);     /* column by column, by DMA */
void lcd_wait(void);                /* until what lcd_send sent is in the panel */

/* display.c: LVGL and the screen (ui/gp150) */
void display_init(void);
uint32_t display_draw(int whole);   /* what changed, or all of it; microseconds until the panel had the last pixel */

/* fx.c: one factory effect at a time; names and parameters are gp_fx_* (ui/gp150/gp_model.h) */
#define FX_COUNT  4
#define FX_FRAMES 64
void fx_setup(void);                /* FPU mode of the modules, before the audio starts */
const char *fx_load(int i);         /* the name, or 0 and the audio goes through dry */
void fx_enable(int on);             /* the module does its own bypass */
void fx_process(float *io, float *aux);
uint32_t fx_load_percent(void);     /* worst block since the last call */
