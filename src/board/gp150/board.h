/* GP-150 board interfaces of the minimal firmware. */
#pragma once

#include <stdint.h>

/* audio.c */
int audio_start(void);              /* codec writes that failed: ADC count | DAC count << 8 */
void audio_stop(void);              /* outputs muted, before a restart */
uint32_t audio_blocks(void);

/* keys.c: bit set = pressed; bits as in the original app (fx-studio docs/controles.md) */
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

/* screen.c */
void screen_draw(void);
void screen_update(uint32_t keys, int audio_running);
