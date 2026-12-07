/*
 * Test screen of the minimal firmware, to check on the pedal: orientation (a coloured line and a name on each
 * side, a white square in the top left corner), colour order (the bars say their colour), the keys (the box of a
 * key lights while it is down) and the audio blocks.
 */
#include "board/gp150/board.h"

#define BLACK  0x0000
#define WHITE  0xffff
#define RED    0xf800
#define GREEN  0x07e0
#define BLUE   0x001f
#define YELLOW 0xffe0
#define DARK   0x2945
#define GREY   0x9cd3

static const uint8_t key_bit[] = { 0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12 };
static const char *const key_name[] = { "0", "1", "2", "3", "4", "5", "8", "9", "10", "11", "12" };
#define KEYS ((int)sizeof key_bit)

static uint32_t shown_keys;
static int shown_audio = -1;

static int text_width(const char *s, int scale)
{
    int n = 0;
    while (s[n])
        n++;
    return n * 6 * scale - scale;
}

static void centred(int cx, int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
    lcd_text(cx - text_width(s, scale) / 2, y, s, scale, fg, bg);
}

static void key_box(int i, int down)
{
    uint16_t bg = down ? WHITE : DARK;
    int x = 29 + 24 * i;
    lcd_fill(x, 163, 22, 24, bg);
    centred(x + 11, 172, key_name[i], 1, down ? BLACK : GREY, bg);
}

void screen_draw(void)
{
    static const struct { const char *name; uint16_t color; } bars[] = {
        { "VERMELHO", RED }, { "VERDE", GREEN }, { "AZUL", BLUE }, { "BRANCO", WHITE },
    };

    lcd_fill(0, 0, 320, 240, BLACK);
    lcd_fill(0, 0, 320, 3, RED);
    lcd_fill(0, 237, 320, 3, GREEN);
    lcd_fill(0, 3, 3, 234, BLUE);
    lcd_fill(317, 3, 3, 234, YELLOW);
    lcd_fill(6, 6, 12, 12, WHITE);

    centred(160, 8, "CIMA", 1, WHITE, BLACK);
    centred(160, 226, "BAIXO", 1, WHITE, BLACK);
    lcd_text(5, 91, "ESQ", 1, WHITE, BLACK);
    lcd_text(298, 91, "DIR", 1, WHITE, BLACK);
    centred(160, 30, "GP-150 WAVEOD", 3, WHITE, BLACK);

    for (int i = 0; i < 4; i++) {
        lcd_fill(26 + 68 * i, 70, 64, 50, bars[i].color);
        centred(58 + 68 * i, 126, bars[i].name, 1, WHITE, BLACK);
    }

    centred(160, 149, "TECLAS", 1, GREY, BLACK);
    for (int i = 0; i < KEYS; i++)
        key_box(i, 0);
    centred(160, 198, "A E B POR 1 S: ATUALIZACAO", 1, GREY, BLACK);
    shown_keys = 0;
    shown_audio = -1;
}

void screen_update(uint32_t keys, int audio_running)
{
    for (int i = 0; i < KEYS; i++)
        if ((keys ^ shown_keys) >> key_bit[i] & 1)
            key_box(i, keys >> key_bit[i] & 1);
    shown_keys = keys;
    if (audio_running != shown_audio) {
        shown_audio = audio_running;
        centred(160, 212, audio_running ? "  AUDIO OK  " : "AUDIO PARADO", 1, audio_running ? GREEN : RED, BLACK);
    }
}
