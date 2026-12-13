/*
 * Screen of the GP-150: ST7789, 240 x 320 panel used sideways (320 x 240), on LPSPI4 at 66 MHz.
 *   reset GPIO2[7], data/command GPIO2[1]; chip select, clock and data are the LPSPI4 pins (pins_init);
 *   backlight: FlexPWM2 submodule 0, output A (GPIO_B0_06).
 * Command sequence and timing as the V1.1.1 app (board_v111.h; its 0x2fb88 / 0x2fbf0). As there, the column
 * address of the panel is the y of the screen and the row address is x, so pixels are sent column by column
 * (display.c turns what LVGL draws).
 * Pixels go as 16-bit frames, most significant byte first: RAMCTRL is left at the big-endian order for that
 * (the original sets little-endian and swaps in its driver).
 */
#include "board/gp150/board.h"
#include "board/gp150/board_v111.h"
#include "board/gp150/rt1062/board.h"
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
#define SPI_DER     (LPSPI4 + 0x1c)
#define LCD_CH      7                       /* eDMA channel, below the audio's 10 and 26 in priority */
#define LCD_REQUEST 80u                     /* DMAMUX source: LPSPI4 transmit */
#define DMA0_CDNE   0x400e801cu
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

static volatile int sending;

/* pixels in the panel's order (columns), by eDMA channel 7 as the original; returns at once */
void lcd_send(int x, int y, int w, int h, const uint16_t *pixels)
{
    uint32_t t = DMA_TCD(LCD_CH), n = (uint32_t)(w * h);
    lcd_wait();
    window(x, y, w, h);
    R8(DMA0_CDNE) = LCD_CH;
    R16(t + 0x1c) = 0;
    R32(t + 0x00) = (uint32_t)(uintptr_t)pixels;
    R16(t + 0x04) = 2;                          /* source offset */
    R16(t + 0x06) = 0x0101;                     /* 16-bit source and destination */
    R32(t + 0x08) = 2;                          /* one pixel per request */
    R32(t + 0x0c) = 0;
    R32(t + 0x10) = SPI_TDR;
    R16(t + 0x14) = 0;
    R16(t + 0x16) = (uint16_t)n;                /* 15360 at most */
    R32(t + 0x18) = 0;
    R16(t + 0x1e) = (uint16_t)n;
    R16(t + 0x1c) = 1u << 3;                    /* the request off after the last one */
    sending = 1;
    R8(DMA0_SERQ) = LCD_CH;
    R32(SPI_DER) = 1;                           /* transmit requests */
}

void lcd_wait(void)
{
    if (!sending)
        return;
    while (!(R16(DMA_TCD(LCD_CH) + 0x1c) & 0x80u)) {}       /* DONE; the watchdog ends a stuck transfer */
    R32(SPI_DER) = 0;
    spi_idle();
    sending = 0;
}

void lcd_init(void)
{
    spi_init();
    R32(DMAMUX(LCD_CH)) = 0;
    R32(DMAMUX(LCD_CH)) = 0x80000000u | LCD_REQUEST;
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

void lcd_backlight(uint32_t percent)
{
    percent = percent > 100 ? 100 : percent;
    R16(BL_MCTRL) = (uint16_t)(R16(BL_MCTRL) | 0x10);        /* clear load-ok */
    /* the pulse goes from VAL2 = -BL_HALF to VAL3: from there, not from zero */
    R16(BL_VAL(3)) = (uint16_t)((int)((BL_FULL + BL_HALF) * percent / 100u) - BL_HALF);
    R16(BL_MCTRL) = (uint16_t)(R16(BL_MCTRL) | 0x101);       /* load-ok and run */
}
