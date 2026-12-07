/*
 * Minimal GP-150 firmware: one factory effect at a time (fx.c) and a screen for it (screen.c).
 *   footswitch A: effect on / off (its LED follows; it blinks fast when the audio blocks stop);
 *   footswitch B: next effect;
 *   footswitch B LED: lit while any key is down; otherwise the codec writes never acknowledged:
 *     off = none, solid = only DAC writes, N short flashes and a pause = N ADC writes (8 at most);
 *   VOL knob: output level; encoders: the effect's parameters (controls.c), faster when turned fast on long ranges;
 *   A + B held for one second: outputs muted, back to the update mode.
 */
#include "board/gp150/board.h"
#include "board/qme200/board.h"
#include "board/qme200/regs.h"
#include "platform/safety.h"
#include "platform/time.h"

void pins_init(void);

#define POLL_MS 10
#define FAST_MS 60              /* detents closer than this on a range of more than 200 steps */
#define FAST_STEPS 20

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
    fx_setup();
    controls_init();
    uint32_t vol = controls_volume();
    audio_set_volume(vol);
    int failed = audio_start();
    safety_feed();
    int fx = 0, on = 1;
    const char *name = fx_load(fx);
    safety_feed();
    lcd_init();
    screen_draw();
    screen_effect(fx, fx_tab(fx), name, on);
    screen_volume(vol);
    int released = 0;
    screen_output(released);
    safety_feed();
    lcd_on();
    safety_feed();

    uint32_t combo = 0, seen = 0, quiet = 0, last = 0, held = 0, both = 0, status_at = 0;
    uint32_t turned_at[ENCODERS] = { 0 };
    int last_turned = -1;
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

        uint32_t v = controls_volume();
        if (v != vol) {
            audio_set_volume(vol = v);
            screen_volume(vol);
        }
        for (int e = 0; e < ENCODERS; e++) {
            int steps = controls_turned(e);
            if (!steps)
                continue;
            uint32_t t = time_ms();
            if (e < fx_params()) {
                struct fx_param p;
                fx_param(e, &p);
                if ((p.max - p.min) / p.step > 200.0f && t - turned_at[e] < FAST_MS)
                    steps *= FAST_STEPS;
            }
            turned_at[e] = t;
            if (fx_turn(e, steps)) {
                if (last_turned >= 0 && last_turned != e)
                    screen_param(last_turned, 0);
                screen_param(last_turned = e, 1);
            }
        }

        if (audio_outputs_poll() != released) {
            released = !released;
            screen_output(released);
        }

        /* a footswitch acts on release, so that A + B does not also toggle or step; two equal reads debounce */
        uint32_t feet = keys & last & (KEY_FS_A | KEY_FS_B);
        int released = !((keys | last) & (KEY_FS_A | KEY_FS_B));
        last = keys;
        held |= feet;
        both |= feet == (KEY_FS_A | KEY_FS_B);
        if (released && held) {
            if (!both && held == KEY_FS_A) {
                on = !on;
                fx_enable(on);
                screen_on(on);
            } else if (!both && held == KEY_FS_B) {
                fx = (fx + 1) % FX_COUNT;
                on = 1;
                fx_enable(on);
                audio_mute(1);
                time_delay_ms(10);
                name = fx_load(fx);
                time_delay_ms(10);
                audio_mute(0);
                safety_feed();
                screen_effect(fx, fx_tab(fx), name, on);
                last_turned = -1;
            }
            held = both = 0;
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
        leds_set(quiet >= 100 ? now % 200 < 100 : on, keys || code);
        if (now - status_at >= 500) {
            status_at = now;
            screen_status(fx_load_percent(), quiet < 100);
        }
    }
}
