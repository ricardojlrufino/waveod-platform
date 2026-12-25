/* Pin mux and GPIO outputs as the V1.1.1 app leaves them (board_v111.h). */
#include "board/gp150/board_v111.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

/* by DR_SET / DR_CLEAR: the Bluetooth interrupt writes GPIO2 too (bt.c), and no read of the port comes between */
void gpio_write(uint32_t gpio, int pin, int value)
{
    R32(gpio + (value ? 0x84 : 0x88)) = 1u << pin;
}

void gpio_init(uint32_t gpio, int pin, int output, int value)
{
    R32(gpio + 0x14) &= ~(1u << pin);
    if (output) {
        gpio_write(gpio, pin, value);
        R32(gpio + 4) |= 1u << pin;
    } else {
        R32(gpio + 4) &= ~(1u << pin);
    }
}

#define COUNT(t) (sizeof t / sizeof t[0])

void pins_init(void)
{
    for (unsigned i = 0; i < COUNT(iomux_v111); i++)
        R32(iomux_v111[i][0]) = iomux_v111[i][1];
    for (unsigned i = 0; i < COUNT(gpio_out_v111); i++)
        gpio_init(gpio_out_v111[i][0], (int)gpio_out_v111[i][1], 1, 0);
    for (unsigned i = 0; i < COUNT(gpio_high_v111); i++) {
        gpio_write(gpio_high_v111[i][0], (int)gpio_high_v111[i][1], 1);
        time_delay_ms(10);
    }
}
