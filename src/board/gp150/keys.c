/*
 * Keys and footswitch LEDs: one byte of shift register (load GPIO2[21], clock GPIO2[11], data out GPIO2[25],
 * data in GPIO2[24], output latch GPIO2[14]; the original's 0x22518) plus five direct inputs. The byte shifted
 * out drives the RGB LEDs of footswitch A (bits 0-2) and B (bits 3-5), lit at 0.
 */
#include "board/gp150/board.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

static uint8_t led_byte = 0x3f;

static uint8_t shift_xfer(uint8_t out)
{
    uint8_t in = 0;
    gpio_write(GPIO2, 21, 0);
    time_delay_us(1);
    gpio_write(GPIO2, 21, 1);
    for (int k = 7; k >= 0; k--) {
        gpio_write(GPIO2, 25, (out >> k) & 1);
        in |= (uint8_t)(((R32(GPIO2 + 8) >> 24) & 1u) << k);
        gpio_write(GPIO2, 11, 1);
        time_delay_us(1);
        gpio_write(GPIO2, 11, 0);
        time_delay_us(1);
    }
    gpio_write(GPIO2, 14, 1);
    time_delay_us(1);
    gpio_write(GPIO2, 14, 0);
    return in;
}

void leds_set(int fs_a, int fs_b)
{
    led_byte = (uint8_t)(0x3f & ~((fs_a ? 1u : 0u) | (fs_b ? 1u << 3 : 0u)));
}

uint32_t keys_read(void)
{
    uint32_t keys = (uint32_t)(uint8_t)~shift_xfer(led_byte) & 0x3fu;
    uint32_t g1 = R32(GPIO1 + 8), g2 = R32(GPIO2 + 8), g3 = R32(GPIO3 + 8);
    if (!(g3 & (1u << 2))) keys |= KEY_FS_A;
    if (!(g3 & (1u << 3))) keys |= KEY_FS_B;
    if (!(g2 & (1u << 26))) keys |= KEY_PARA;
    if (!(g1 & (1u << 19))) keys |= 1u << 11;
    if (!(g1 & (1u << 20))) keys |= 1u << 12;
    return keys;
}
