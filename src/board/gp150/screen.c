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
    centred(160, 211, released ? "  SAIDA LIBERADA  " : "SAIDA EM SILENCIO", 1, released ? GREEN : RED, BLACK);
}

void screen_effect(int i, const char *tab, const char *name, int on)
{
    char pos[] = "0 / 0";
    pos[0] = (char)('1' + i);
    pos[4] = (char)('0' + FX_COUNT);
    lcd_fill(0, 40, 320, 100, BLACK);
    centred(160, 46, tab, 2, YELLOW, BLACK);
    centred(280, 50, pos, 1, GREY, BLACK);
    centred(160, 84, name ? name : "SEM EFEITO", 4, WHITE, BLACK);
    screen_on(on);
}

void screen_on(int on)
{
    uint16_t bg = on ? GREEN : DARK;
    lcd_fill(80, 128, 160, 28, bg);
    centred(160, 135, on ? "LIGADO" : "DESLIGADO", 2, on ? BLACK : GREY, bg);
}

/* three characters: dB below one unit of the effects, "---" under -90 */
static void decibels(char *at, float v)
{
    int db = 0;
    if (v < 3.2e-5f) {
        at[0] = at[1] = at[2] = '-';
        return;
    }
    for (; v < 0.891f; v *= 1.122f)
        db--;
    for (; v >= 1.0f; v /= 1.122f)
        db++;
    number(at, (uint32_t)(db < 0 ? -db : db));
    if (db < 0)
        at[db > -10 ? 1 : 0] = '-';
}

void screen_levels(float in_peak, float out_peak, float word0, float word3, uint32_t invalid)
{
    char line[] = "ENT     DB    SAI     DB    NAN    ";
    decibels(line + 4, in_peak);
    decibels(line + 18, out_peak);
    number(line + 32, invalid);
    centred(160, 173, line, 1, YELLOW, BLACK);
    char raw[] = "BRUTO  P0     DB    P3     DB";
    decibels(raw + 10, word0);
    decibels(raw + 23, word3);
    centred(160, 185, raw, 1, YELLOW, BLACK);
}

void screen_bench(int input, int steps_down)
{
    static const char *const in_name[] = { "P0 ", "MIX", "P3 " };
    static const char *const out_name[] = { "  0", " -6", "-12", "-18" };
    char line[] = "SAVE ENTRADA:        GLOBAL SAIDA:       ";
    for (int i = 0; i < 3; i++) {
        line[14 + i] = in_name[input][i];
        line[35 + i] = out_name[steps_down][i];
    }
    centred(160, 199, line, 1, WHITE, BLACK);
}

void screen_status(uint32_t percent, int audio_running)
{
    char load[] = "DSP     %";
    number(load + 4, percent);
    centred(160, 161, load, 1, WHITE, BLACK);
    centred(160, 221, audio_running ? "  AUDIO OK  " : "AUDIO PARADO", 1, audio_running ? GREEN : RED, BLACK);
}
