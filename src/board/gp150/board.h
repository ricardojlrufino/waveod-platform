/* GP-150 board interfaces of the minimal firmware. */
#pragma once

#include <stdint.h>

/* audio.c */
int audio_start(void);              /* codec writes that failed: ADC count | DAC count << 8 */
void audio_stop(void);              /* outputs muted, before a restart */
uint32_t audio_blocks(void);
void audio_mute(int on);            /* faded */
enum { INPUT_WORD0, INPUT_MIX, INPUT_WORD3, INPUT_MODES };
void audio_set_input(int mode);
int audio_outputs_poll(void);               /* every 10 ms; 1 = the analog outputs are released */
void audio_set_output(int steps_down);      /* of 6 dB below the original's level */
void audio_raw_peaks(float *word0, float *word3);   /* since the last call, 1.0 = full scale */
uint32_t audio_levels(float *in_peak, float *out_peak);    /* peaks since the last call; blocks with a NaN */

/* keys.c: bit set = pressed; bits as in the original app (fx-studio docs/controles.md) */
#define KEY_GLOBAL (1u << 2)
#define KEY_SAVE (1u << 3)
#define KEY_FS_A (1u << 8)
#define KEY_FS_B (1u << 9)
#define KEY_PARA (1u << 10)
uint32_t keys_read(void);
void leds_set(int fs_a, int fs_b);

/* lcd.c: 320 x 240, colours in RGB565 */
void lcd_init(void);                /* panel reset and set up, display still off */
void lcd_on(void);                  /* display and backlight on */
void lcd_fill(int x, int y, int w, int h, uint16_t color);
void lcd_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg);     /* 6 x 7 cells times scale */

/* fx.c: one factory effect at a time */
#define FX_COUNT  4
#define FX_FRAMES 64
void fx_setup(void);                /* FPU mode of the modules, before the audio starts */
const char *fx_load(int i);         /* the name, or 0 and the audio goes through dry */
const char *fx_tab(int i);
void fx_enable(int on);             /* the module does its own bypass */
void fx_process(float *io, float *aux);
uint32_t fx_load_percent(void);     /* worst block since the last call */

/* screen.c */
void screen_draw(void);
void screen_effect(int i, const char *tab, const char *name, int on);
void screen_on(int on);
void screen_status(uint32_t percent, int audio_running);
void screen_levels(float in_peak, float out_peak, float word0, float word3, uint32_t invalid);
void screen_bench(int input, int steps_down);
void screen_output(int released);
