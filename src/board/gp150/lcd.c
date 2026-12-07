/*
 * Screen of the GP-150: ST7789, 240 x 320 panel used sideways (320 x 240), on LPSPI4 at 66 MHz.
 *   reset GPIO2[7], data/command GPIO2[1]; chip select, clock and data are the LPSPI4 pins (pins_init);
 *   backlight: FlexPWM2 submodule 0, output A (GPIO_B0_06).
 * Command sequence and timing as the V1.1.1 app (board_v111.h; its 0x2fb88 / 0x2fbf0). As there, the column
 * address of the panel is the y of the screen and the row address is x, so pixels are sent column by column.
 * Pixels go as 16-bit frames, most significant byte first: RAMCTRL is left at the big-endian order for that
 * (the original sets little-endian and swaps in its driver).
 */
#include "board/gp150/board.h"
#include "board/gp150/board_v111.h"
#include "board/qme200/board.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

#define LPSPI4      0x403a0000u
#define SPI_CR      (LPSPI4 + 0x10)
#define SPI_SR      (LPSPI4 + 0x14)
#define SPI_CFGR1   (LPSPI4 + 0x24)
#define SPI_CCR     (LPSPI4 + 0x40)
#define SPI_FCR     (LPSPI4 + 0x58)
#define SPI_FSR     (LPSPI4 + 0x5c)
#define SPI_TCR     (LPSPI4 + 0x60)
#define SPI_TDR     (LPSPI4 + 0x64)
#define CR_MEN      (1u << 0)
#define CR_RST      (1u << 1)
#define SR_TDF      (1u << 0)
#define SR_MBF      (1u << 24)
#define TCR_RXMSK   (1u << 19)

#define PWM2        0x403e0000u
#define BL_INIT    (PWM2 + 0x02)
#define BL_CTRL2   (PWM2 + 0x04)
#define BL_CTRL    (PWM2 + 0x06)
#define BL_VAL(n)  (PWM2 + 0x0a + 4 * (n))
#define BL_OCTRL   (PWM2 + 0x22)
#define BL_DISMAP  (PWM2 + 0x2c)
#define BL_OUTEN   (PWM2 + 0x180)
#define BL_MCTRL   (PWM2 + 0x188)
#define BL_HALF    18750               /* period of 37500 counts of 75 MHz: 2 kHz */
#define BL_FULL    16441               /* the original's brightness 100 */

#define PIN_DC      1
#define PIN_RESET   7

static void spi_idle(void)
{
    while ((R32(SPI_FSR) & 0x1fu) || (R32(SPI_SR) & SR_MBF)) {}
}

static void spi_frame(unsigned bits)
{
    spi_idle();
    R32(SPI_TCR) = TCR_RXMSK | (bits - 1);
}

static void spi_put(uint32_t v)
{
    while (!(R32(SPI_SR) & SR_TDF)) {}
    R32(SPI_TDR) = v;
}

static void spi_init(void)
{
    /* root 132 MHz: PLL2 (528 MHz) / 4, as the original; changed with the clock gate closed */
    R32(CCM_CCGR(1)) &= ~(3u << 6);
    R32(CCM_CBCMR) = (R32(CCM_CBCMR) & ~((3u << 4) | (7u << 26))) | (2u << 4) | (3u << 26);
    R32(CCM_CCGR(1)) |= 3u << 6;
    R32(SPI_CR) = CR_RST;
    R32(SPI_CR) = 0;
    R32(SPI_CFGR1) = 1;                 /* master */
    R32(SPI_CCR) = 0;                   /* SCK = root / 2 */
    R32(SPI_FCR) = 15;                  /* TDF while there is room in the 16-word FIFO */
    R32(SPI_CR) = CR_MEN;
}

static void command(uint8_t cmd, const uint8_t *data, unsigned n)
{
    spi_frame(8);
    gpio_write(GPIO2, PIN_DC, 0);
    spi_put(cmd);
    spi_idle();
    gpio_write(GPIO2, PIN_DC, 1);
    for (unsigned i = 0; i < n; i++)
        spi_put(data[i]);
    spi_idle();
}

/* address window in screen coordinates, then "memory write": pixels follow, column by column */
static void window(int x, int y, int w, int h)
{
    const uint8_t col[4] = { 0, (uint8_t)y, 0, (uint8_t)(y + h - 1) };
    const uint8_t row[4] = { (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)((x + w - 1) >> 8), (uint8_t)(x + w - 1) };
    command(0x2a, col, 4);
    command(0x2b, row, 4);
    command(0x2c, 0, 0);
    spi_frame(16);
}

void lcd_fill(int x, int y, int w, int h, uint16_t color)
{
    window(x, y, w, h);
    for (int i = w * h; i > 0; i--)
        spi_put(color);
    spi_idle();
}

/* 5 x 7 glyphs, one byte per row, bit 4 on the left */
static const char chars[] = " -.:/%+0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const uint8_t glyphs[][7] = {
    {0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 14, 0, 0, 0}, {0, 0, 0, 0, 0, 12, 12}, {0, 12, 12, 0, 12, 12, 0},
    {1, 1, 2, 4, 8, 16, 16}, {24, 25, 2, 4, 8, 19, 3}, {0, 4, 4, 31, 4, 4, 0},
    {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31}, {31, 2, 4, 2, 1, 17, 14},
    {2, 6, 10, 18, 31, 2, 2}, {31, 16, 30, 1, 1, 17, 14}, {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},
    {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12},
    {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30}, {14, 17, 16, 16, 16, 17, 14},
    {28, 18, 17, 17, 17, 18, 28}, {31, 16, 16, 30, 16, 16, 31}, {31, 16, 16, 30, 16, 16, 16},
    {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17}, {14, 4, 4, 4, 4, 4, 14}, {7, 2, 2, 2, 2, 18, 12},
    {17, 18, 20, 24, 20, 18, 17}, {16, 16, 16, 16, 16, 16, 31}, {17, 27, 21, 21, 17, 17, 17},
    {17, 17, 25, 21, 19, 17, 17}, {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 16, 16, 16},
    {14, 17, 17, 17, 21, 18, 13}, {30, 17, 17, 30, 20, 18, 17}, {15, 16, 16, 14, 1, 1, 30},
    {31, 4, 4, 4, 4, 4, 4}, {17, 17, 17, 17, 17, 17, 14}, {17, 17, 17, 17, 17, 10, 4},
    {17, 17, 17, 21, 21, 21, 10}, {17, 17, 10, 4, 10, 17, 17}, {17, 17, 17, 10, 4, 4, 4}, {31, 1, 2, 4, 8, 16, 31},
};

void lcd_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
    for (; *s; s++, x += 6 * scale) {
        unsigned g = 0;
        char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;        /* upper case only */
        while (chars[g] && chars[g] != c)
            g++;
        if (!chars[g])
            g = 0;
        window(x, y, 6 * scale, 7 * scale);
        for (int cx = 0; cx < 6 * scale; cx++)
            for (int cy = 0; cy < 7 * scale; cy++)
                spi_put(cx / scale < 5 && (glyphs[g][cy / scale] >> (4 - cx / scale) & 1) ? fg : bg);
        spi_idle();
    }
}

void lcd_init(void)
{
    spi_init();
    gpio_write(GPIO2, PIN_RESET, 1);
    time_delay_ms(1);
    gpio_write(GPIO2, PIN_RESET, 0);
    time_delay_ms(10);
    gpio_write(GPIO2, PIN_RESET, 1);
    time_delay_ms(20);
    for (unsigned i = 0; i < sizeof lcd_v111; i += 2 + lcd_v111[i + 1]) {
        static const uint8_t big_endian[2] = { 0x00, 0xf0 };
        uint8_t cmd = lcd_v111[i];
        command(cmd, cmd == 0xb0 ? big_endian : &lcd_v111[i + 2], lcd_v111[i + 1]);
    }
}

/* after the first picture is in the panel's memory: display on, then the backlight */
void lcd_on(void)
{
    time_delay_ms(50);
    command(0x29, 0, 0);

    R16(BL_MCTRL) = (uint16_t)(R16(BL_MCTRL) | 0x10);        /* clear load-ok */
    R16(BL_CTRL2) = 0xa040;                                   /* independent outputs */
    R16(BL_CTRL) = 0x0410;                                    /* IPG / 2, reload on a full cycle */
    R16(BL_DISMAP) = (uint16_t)(R16(BL_DISMAP) & ~0xfu);     /* faults do not gate the output */
    R16(BL_OCTRL) = 0;
    R16(BL_INIT) = (uint16_t)-BL_HALF;
    R16(BL_VAL(0)) = 0;
    R16(BL_VAL(1)) = BL_HALF - 1;
    R16(BL_VAL(2)) = (uint16_t)-BL_HALF;
    R16(BL_VAL(3)) = BL_FULL;
    R16(BL_OUTEN) = (uint16_t)(R16(BL_OUTEN) | 0x100);       /* submodule 0, output A */
    R16(BL_MCTRL) = (uint16_t)(R16(BL_MCTRL) | 0x101);       /* load-ok and run */
}
