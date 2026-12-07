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

/* keys.c: bit set = pressed; bits as in the original app (fx-studio docs/controles.md) */
#define KEY_GLOBAL (1u << 2)
#define KEY_SAVE (1u << 3)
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
struct fx_param { const char *name; float min, max, step, value; };
int fx_params(void);                /* of the loaded effect, one per encoder */
void fx_param(int k, struct fx_param *out);
int fx_turn(int k, int steps);
uint32_t fx_load_percent(void);     /* worst block since the last call */

/* screen.c */
void screen_draw(void);
void screen_effect(int i, const char *tab, const char *name, int on);
void screen_on(int on);
void screen_status(uint32_t percent, int audio_running);
void screen_param(int k, int turned);
void screen_params(void);
void screen_volume(uint32_t v);
void screen_output(int released);
