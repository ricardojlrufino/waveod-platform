/* Screen of the minimal firmware: the effect that is loaded, whether it is on, its processing load and audio. */
#include "board/gp150/board.h"
#include "platform/safety.h"

#define BLACK  0x0000
#define WHITE  0xffff
#define RED    0xf800
#define GREEN  0x07e0
#define YELLOW 0xffe0
#define DARK   0x2945
#define GREY   0x9cd3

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

static void number(char *at, uint32_t v)        /* three characters, right aligned */
{
    if (v > 999)
        v = 999;
    for (int i = 2; i >= 0; i--, v /= 10)
        at[i] = v || i == 2 ? (char)('0' + v % 10) : ' ';
}

static void hex(char *at, uint32_t v)
{
    for (int i = 7; i >= 0; i--, v >>= 4)
        at[i] = "0123456789ABCDEF"[v & 15u];
}

/* what ended the previous run, when it was a crash: cause (platform/safety.h), code address, fault status */
static void crash_line(void)
{
    struct crash_info c;
    if (!safety_last_crash(&c))
        return;
    char line[] = "FALHA 0  PC 00000000  ST 00000000";
    line[6] = (char)('0' + c.cause % 10);
    hex(line + 12, c.pc);
    hex(line + 25, c.detail);
    centred(160, 231, line, 1, RED, BLACK);
}

void screen_draw(void)
{
    lcd_fill(0, 0, 320, 240, BLACK);
    centred(160, 10, "GP-150 WAVEOD", 2, GREY, BLACK);
    lcd_fill(10, 32, 300, 1, DARK);
    crash_line();
}

void screen_output(int released)
{
    centred(160, 221, released ? "        " : "SILENCIO", 1, RED, BLACK);
}

void screen_effect(int i, const char *tab, const char *name, int on)
{
    char pos[] = "0 / 0";
    pos[0] = (char)('1' + i);
    pos[4] = (char)('0' + FX_COUNT);
    lcd_fill(0, 36, 320, 82, BLACK);
    centred(160, 40, tab, 2, YELLOW, BLACK);
    centred(280, 44, pos, 1, GREY, BLACK);
    centred(160, 62, name ? name : "SEM EFEITO", 3, WHITE, BLACK);
    screen_on(on);
    screen_params();
}

void screen_on(int on)
{
    uint16_t bg = on ? GREEN : DARK;
    lcd_fill(80, 90, 160, 22, bg);
    centred(160, 94, on ? "LIGADO" : "DESLIGADO", 2, on ? BLACK : GREY, bg);
}

/* five characters, right aligned: ON / OFF for a switch, one decimal when the steps are smaller than one */
static void value_text(char *at, const struct fx_param *p)
{
    for (int i = 0; i < 5; i++)
        at[i] = ' ';
    if (p->min == 0.0f && p->max == 1.0f && p->step == 1.0f) {
        const char *s = p->value >= 0.5f ? " ON" : "OFF";
        for (int i = 0; i < 3; i++)
            at[2 + i] = s[i];
        return;
    }
    int tenths = p->step < 0.999f;
    uint32_t v = (uint32_t)(p->value * (tenths ? 10.0f : 1.0f) + 0.5f);
    int i = 4;
    if (tenths) {
        at[i--] = (char)('0' + v % 10);
        at[i--] = '.';
        v /= 10;
    }
    do {
        at[i--] = (char)('0' + v % 10);
        v /= 10;
    } while (v && i >= 0);
}

/* one row per encoder; the one turned last in yellow */
void screen_param(int k, int turned)
{
    char line[] = "E0                     ";       /* name from 3, value from 18 */
    uint16_t colour = turned ? YELLOW : WHITE;
    line[1] = (char)('1' + k);
    if (k < fx_params()) {
        struct fx_param p;
        fx_param(k, &p);
        for (int i = 0; i < 14 && p.name[i]; i++)
            line[3 + i] = p.name[i];
        value_text(line + 18, &p);
    } else {
        line[3] = '-';
        colour = DARK;
    }
    lcd_text(22, 122 + 19 * k, line, 2, colour, BLACK);
}

void screen_params(void)
{
    for (int k = 0; k < ENCODERS; k++)
        screen_param(k, 0);
}

void screen_volume(uint32_t v)
{
    char line[] = "VOL    ";
    number(line + 4, (v * 100 + 127) / 255);
    lcd_text(22, 200, line, 2, GREEN, BLACK);
    uint32_t w = v * 180 / 255;
    lcd_fill(118, 201, (int)w + 1, 12, GREEN);
    lcd_fill(119 + (int)w, 201, 180 - (int)w, 12, DARK);
}

void screen_status(uint32_t percent, int audio_running)
{
    char load[] = "DSP     %";
    number(load + 4, percent);
    lcd_text(22, 221, load, 1, GREY, BLACK);
    centred(260, 221, audio_running ? "  AUDIO OK  " : "AUDIO PARADO", 1, audio_running ? GREEN : RED, BLACK);
}
