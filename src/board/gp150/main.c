/*
 * Minimal GP-150 firmware: audio straight through and a test screen (screen.c).
 *   footswitch A LED: blinks once a second while audio blocks arrive, stays lit when they stop;
 *   footswitch B LED: lit while any key is down; otherwise the codec writes never acknowledged:
 *     off = none, solid = only DAC writes, N short flashes and a pause = N ADC writes (8 at most);
 *   A + B held for one second: outputs muted, back to the update mode.
 */
#include "board/gp150/board.h"
#include "board/qme200/board.h"
#include "board/qme200/regs.h"
#include "platform/safety.h"
#include "platform/time.h"

void pins_init(void);

#define POLL_MS 10

int main(void)
{
    for (int i = 0; i < 8; i++)
        R32(CCM_CCGR(i)) = 0xffffffffu;
    R32(DMA0_ERQ) = 0;
    safety_boot();
    system_memory_init();
    uint32_t hz = system_measure_core_hz();
    if (clock_init())
        hz = system_measure_core_hz();
    time_init(hz);
    __asm volatile("msr basepri, %0" :: "r"(0u) : "memory");
    __asm volatile("cpsie i" ::: "memory");

    pins_init();
    safety_arm();
    int failed = audio_start();
    safety_feed();
    lcd_init();
    screen_draw();
    safety_feed();
    lcd_on();
    safety_feed();

    uint32_t combo = 0, seen = 0, quiet = 0;
    for (;;) {
        time_delay_ms(POLL_MS);
        safety_feed();
        uint32_t keys = keys_read();

        combo = (keys & (KEY_FS_A | KEY_FS_B)) == (KEY_FS_A | KEY_FS_B) ? combo + POLL_MS : 0;
        if (combo >= 1000) {
            safety_disarm();                /* the bootloader does not feed a watchdog */
            audio_stop();
            system_reset_to_bootloader();
        }

        uint32_t blocks = audio_blocks();
        quiet = blocks == seen ? quiet + POLL_MS : 0;
        seen = blocks;
        uint32_t now = time_ms();
        int adc = failed & 0xff, code = !!(failed >> 8);
        if (adc) {                          /* flashes of 150 ms every 400 ms, then 1.5 s dark */
            uint32_t n = adc > 8 ? 8u : (uint32_t)adc, t = now % (n * 400u + 1500u);
            code = t < n * 400u && t % 400u < 150u;
        }
        leds_set(quiet >= 100 || now % 1000 < 500, keys || code);
        screen_update(keys, quiet < 100);
    }
}
