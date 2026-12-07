/*
 * Minimal GP-150 firmware: one factory effect at a time (fx.c) and the screens to use it (ui/gp150, display.c).
 * E0 (the PARA encoder), BACK and E1-E3 navigate and edit as ui/gp150/gp_app.h says.
 *   footswitch A: effect on / off (its LED follows; it blinks fast when the audio blocks stop);
 *   footswitch B: next effect;
 *   footswitch B LED: lit while any key is down; otherwise the codec writes never acknowledged:
 *     off = none, solid = only DAC writes, N short flashes and a pause = N ADC writes (8 at most);
 *   VOL knob: output level;
 *   A + B held for one second: outputs muted, back to the update mode.
 */
#include "board/gp150/board.h"
#include "board/qme200/board.h"
#include "board/qme200/regs.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_ui.h"

void pins_init(void);

#define POLL_MS 10
#define METER_MS 50

static int loaded_effect = -1;
static int redraw_whole;

/* another effect: loaded with the output faded out */
void gp_fx_select(int block, int on)
{
    fx_enable(on);
    if (block == loaded_effect)
        return;
    loaded_effect = block;
    audio_mute(1);
    time_delay_ms(10);
    fx_load(block);
    time_delay_ms(10);
    audio_mute(0);
    safety_feed();
    redraw_whole = 1;                   /* timed with the audio running */
}

static void hex(char *at, uint32_t v)
{
    for (int i = 7; i >= 0; i--, v >>= 4)
        at[i] = "0123456789ABCDEF"[v & 15u];
}

/* what ended the previous run, when it was a crash: cause (platform/safety.h), code address, fault status */
static const char *crash_text(void)
{
    static char line[] = "FALHA 0  PC 00000000  ST 00000000";
    struct crash_info c;
    if (!safety_last_crash(&c))
        return 0;
    line[6] = (char)('0' + c.cause % 10);
    hex(line + 12, c.pc);
    hex(line + 25, c.detail);
    return line;
}

/* the changes to the screen; a redraw of the whole screen is timed and the time goes on it */
static void draw(void)
{
    int whole = redraw_whole;
    redraw_whole = 0;
    gp_ui_show();
    uint32_t us = display_draw(whole);
    if (whole)
        gp_status.redraw_ms = (us + 500) / 1000;
    safety_feed();
}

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
    gp_app_init();                          /* loads the first effect */
    lcd_init();
    safety_feed();
    display_init();
    gp_status.volume = vol;
    gp_status.audio_running = 1;
    gp_status.crash = crash_text();
    redraw_whole = 1;
    draw();
    draw();                                 /* the time of that one */
    lcd_on();
    safety_feed();

    uint32_t combo = 0, seen = 0, quiet = 0, last = 0, stable = 0, held = 0, both = 0, status_at = 0, meters_at = 0;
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
            gp_status.volume = vol;
        }
        for (int e = 0; e < ENCODERS; e++) {
            int steps = controls_turned(e);
            if (steps)
                gp_app_turn(e, steps, time_ms());
        }
        /* two equal reads debounce */
        if (keys == last)
            stable = keys;
        gp_app_keys(!!(stable & KEY_PARA), !!(stable & KEY_BACK), time_ms());

        /* a footswitch acts on release, so that A + B does not also toggle or step */
        uint32_t feet = keys & last & (KEY_FS_A | KEY_FS_B);
        int lifted = !((keys | last) & (KEY_FS_A | KEY_FS_B));
        last = keys;
        held |= feet;
        both |= feet == (KEY_FS_A | KEY_FS_B);
        if (lifted && held) {
            if (!both && held == KEY_FS_A)
                gp_app_foot_a();
            else if (!both && held == KEY_FS_B)
                gp_app_foot_b();
            held = both = 0;
        }

        gp_status.outputs_released = audio_outputs_poll();
        uint32_t blocks = audio_blocks();
        quiet = blocks == seen ? quiet + POLL_MS : 0;
        seen = blocks;
        uint32_t now = time_ms();
        int adc = failed & 0xff, code = !!(failed >> 8);
        if (adc) {                          /* flashes of 150 ms every 400 ms, then 1.5 s dark */
            uint32_t n = adc > 8 ? 8u : (uint32_t)adc, t = now % (n * 400u + 1500u);
            code = t < n * 400u && t % 400u < 150u;
        }
        leds_set(quiet >= 100 ? now % 200 < 100 : gp_state.on, keys || code);
        if (now - status_at >= 500) {
            status_at = now;
            gp_status.dsp = fx_load_percent();
        }
        if (now - meters_at >= METER_MS) {
            float in, out;
            meters_at = now;
            audio_peaks(&in, &out);
            gp_app_meters(in, out);
        }
        gp_status.audio_running = quiet < 100;
        draw();
    }
}
