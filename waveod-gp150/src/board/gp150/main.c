/*
 * Minimal GP-150 firmware: factory effects in series (fx.c) and the screens to use it (ui/gp150, display.c).
 * E0 (the PARA encoder), BACK, EDIT and E1-E3 navigate and edit as ui/gp150/gp_app.h says.
 *   footswitch A: selected block on / off; deletes a picked block, LED lit meanwhile (the LED follows; it blinks fast when the audio blocks stop);
 *   footswitch B: selects the next block; on the home screen A / B and everywhere A / B held: previous / next preset,
 *     but B held 1 s there is stomp mode on / off (ui/gp150/gp_app.h);
 *   BT: the Bluetooth radio on / off (bt.c);
 *   GLOBAL: its screen, again to leave;
 *   BACK held while it is turned on: without the installed effects (vfx.h);
 *   A + B pressed and released within 1 s: the tuner;
 *   footswitch B LED: lit while any key is down; otherwise the codec writes never acknowledged:
 *     off = none, solid = only DAC writes, N short flashes and a pause = N ADC writes (8 at most);
 *   VOL knob: output level;
 *   A + B held for one second: outputs muted, back to the update mode.
 */
#include "board/gp150/board.h"
#include "platform/midi_hw.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "model/tuner.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "board/gp150/suite.h"
#include "engine/gp150/box_msgs.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#include "ui/gp150/gp_ui.h"

void pins_init(void);

#define POLL_MS 10
#define METER_MS 50
#define RESTART_MS 300                  /* for the answer to leave, over Bluetooth too */

extern uint32_t __sdram_bss_start[], __sdram_bss_end[];

static int redraw_whole;

void gp_fx_mute(int on)
{
    if (on)
        audio_mute(1);
    time_delay_ms(10);                  /* faded out before the change, settled after it */
    if (!on)
        audio_mute(0);
    safety_feed();
}

static void hex(char *at, uint32_t v)
{
    for (int i = 7; i >= 0; i--, v >>= 4)
        at[i] = "0123456789ABCDEF"[v & 15u];
}

/* what ended the previous run, when it was a crash: cause (platform/safety.h), code address, fault status */
static const char *crash_text(void)
{
    static char line[] = "FAULT 0  PC 00000000  ST 00000000";
    struct crash_info c;
    if (!safety_last_crash(&c))
        return 0;
    line[6] = (char)('0' + c.cause % 10);
    hex(line + 12, c.pc);
    hex(line + 25, c.detail);
    return line;
}

/* the tuner while its screen is up; its readings into gp_status */
static void tuner_run(void)
{
    static int a4;                      /* 0 = not running */
    int want = gp_state.screen == GP_TUNER ? (int)gp_state.a4 : 0;
    if (want != a4) {
        if (a4)
            tuner_stop();
        if (want)
            tuner_start((uint16_t)want, 1, 0);     /* one note: no strummed view */
        a4 = want;
    }
    if (!a4 || !tuner_poll())
        return;
    struct tuner_reading r;
    tuner_get(&r);
    gp_status.tuner_valid = r.valid;
    gp_status.tuner_note = r.note;
    gp_status.tuner_octave = r.octave;
    gp_status.tuner_cents = (int32_t)(r.cents + (r.cents < 0 ? -0.5f : 0.5f));
    gp_status.tuner_hz10 = (int32_t)(r.hz * 10.0f + 0.5f);
}

/* the computer or the GLOBAL screen asked for the update mode */
static void update_mode(void)
{
    usb_stop();
    safety_disarm();                    /* the bootloader does not feed a watchdog */
    audio_stop();
    system_reset_to_bootloader();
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

/*
 * The EXP / FS jack. GPIO2.22 switches it between the expression input (low) and the two footswitch inputs (high, as
 * the original leaves it, and where MIDI IN is read too: LPUART1's pin, muxed with the others in pins.c).
 */
#define JACK_SETTLE 20                  /* polls after a change of mode before its inputs are believed */
static int jack_settle;

void gp_jack(int mode)
{
    static int uart_on;
    gpio_write(GPIO2, 22, mode != JACK_EXP);
    controls_pedal_enable(mode == JACK_EXP);
    if (mode == JACK_MIDI && !uart_on) {
        midi_hw_init();
        uart_on = 1;
    }
    jack_settle = JACK_SETTLE;
}

/* once per poll */
static void jack_poll(uint32_t keys)
{
    static uint32_t last, stable;
    static int sent = -1;
    uint32_t ext = keys >> 11 & 3u;
    if (jack_settle) {
        jack_settle--;
        last = stable = ext;            /* what is held down now was not just pressed */
        sent = -1;
        return;
    }
    if (gp_state.jack == JACK_MIDI) {
        midi_trs_poll();
        return;
    }
    if (gp_state.jack == JACK_EXP) {
        int v = controls_pedal();
        if (v >= 0 && (sent < 0 || v - sent > 1 || sent - v > 1 || ((v == 0 || v == 127) && v != sent)))
            gp_app_pedal(sent = v);
        return;
    }
    if (ext == last) {                  /* two equal reads debounce */
        for (int n = 0; n < 2; n++)
            if (ext >> n & ~stable >> n & 1u)
                gp_app_ext(n);
        stable = ext;
    }
    last = ext;
}

int main(void)
{
    for (int i = 0; i < 8; i++)
        R32(CCM_CCGR(i)) = 0xffffffffu;
    R32(DMA0_ERQ) = 0;
    safety_boot();
    system_memory_init();
    for (uint32_t *p = __sdram_bss_start; p < __sdram_bss_end; p++)
        *p = 0;
    uint32_t hz = system_measure_core_hz();
    if (clock_init())
        hz = system_measure_core_hz();
    time_init(hz);
    __asm volatile("msr basepri, %0" :: "r"(0u) : "memory");
    __asm volatile("cpsie i" ::: "memory");

    pins_init();
    safety_arm();
    /* a way out of an effect that stops the pedal as it starts: on with BACK held, none of those is there */
    fx_setup(!(keys_read() & keys_read() & KEY_BACK));
    flexspi_init();                         /* for the preset store (flash.c) */
    controls_init();
    uint32_t vol = controls_volume();
    audio_set_volume(vol);
    int failed = audio_start();
    safety_feed();
    gp_app_init();
    gp_jack((int)gp_state.jack);
    bt_init();
    bt_want((int)gp_state.bt);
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
    uint32_t brightness = (uint32_t)gp_state.brightness;
    lcd_backlight(brightness);
    safety_feed();
    box_msgs_init();                        /* the web editor (waveOD's protocol, group 0xF) */
    usb_start();

    uint32_t combo = 0, seen = 0, quiet = 0, last = 0, stable = 0, held = 0, both = 0, bt_key = 0, global_key = 0, status_at = 0, meters_at = 0, leaving = 0, pressed_for = 0, pair = 0;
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

        bt_poll();
        for (int cc, value; bt_cc(&cc, &value);)
            gp_app_cc(cc, value);

        jack_poll(keys);
        int asked = midi_poll();
        if (asked & MIDI_PRESETS)           /* a preset came from the computer */
            redraw_whole = 1;
        if (asked & MIDI_SLOTS) {           /* a response or a capture came or went */
            gp_fx_slots_changed();
            redraw_whole = 1;
        }
        if (box_msgs_slots_changed()) {     /* the same, from the web editor */
            gp_fx_slots_changed();
            redraw_whole = 1;
        }
        if (asked & MIDI_UPDATE) {          /* the computer is about to write a new firmware */
            time_delay_ms(50);              /* for the ACK to leave */
            update_mode();
        }

        leaving += suite_restart() || box_msgs_reload() ? POLL_MS : 0;
        if (leaving >= RESTART_MS) {        /* to list the effects the computer wrote */
            gp_presets_settings_save();
            usb_stop();
            audio_stop();
            system_restart();
        }

        static uint32_t power_at;
        if (time_ms() - power_at >= 2000u) {
            power_at = time_ms();
            int mv = controls_battery_mv(), d = mv - (int)gp_status.battery_mv;
            if (d > 20 || d < -20 || !gp_status.battery_mv)    /* not to redraw at every millivolt */
                gp_status.battery_mv = mv;
            gp_status.charging = (int32_t)(R32(GPIO1 + 8) >> 11 & 1u);
        }

        uint32_t v = controls_volume();
        if (v != vol) {
            audio_set_volume(vol = v);
            gp_status.volume = vol;
            gp_app_wake();
        }
        for (int e = 0; e < ENCODERS; e++) {
            int steps = controls_turned(e);
            if (steps)
                gp_app_turn(e, steps, time_ms());
        }
        /* two equal reads debounce */
        if (keys == last)
            stable = keys;
        int screen = gp_state.screen;
        gp_app_keys(!!(stable & KEY_PARA), !!(stable & KEY_BACK), !!(stable & KEY_EDIT), !!(stable & KEY_SAVE),
                    time_ms());
        if (stable & KEY_BT && !bt_key)
            gp_app_bt();
        bt_key = !!(stable & KEY_BT);
        bt_want((int)gp_state.bt);
        if (stable & KEY_GLOBAL && !global_key) {
            gp_app_global();
            redraw_whole = 1;
        }
        global_key = !!(stable & KEY_GLOBAL);
        gp_status.bt = (int32_t)bt_state();
        if (gp_state.update)
            update_mode();
        uint32_t light = gp_state.dark ? 0u : (uint32_t)gp_state.brightness;
        if (brightness != light)
            lcd_backlight(brightness = light);

        /* a footswitch acts on release, so that A + B does not also toggle or step; held alone it changes the preset
           (or the stomp mode), both let go within the second of the update combo open the tuner */
        uint32_t feet = keys & last & (KEY_FS_A | KEY_FS_B);
        int lifted = !((keys | last) & (KEY_FS_A | KEY_FS_B));
        last = keys;
        held |= feet;
        both |= feet == (KEY_FS_A | KEY_FS_B);
        pair |= feet == (KEY_FS_A | KEY_FS_B);
        pressed_for = feet && !both && (held == KEY_FS_A || held == KEY_FS_B) ? pressed_for + POLL_MS : 0;
        if (pressed_for && pressed_for >= (uint32_t)gp_app_foot_hold_ms(held == KEY_FS_B)) {
            gp_app_foot_hold(held == KEY_FS_B);
            redraw_whole = 1;
            both = 1;                   /* spent: its release does nothing */
            pressed_for = 0;
        }
        /* the looper takes a footswitch as it goes down: its timing is the loop's. B held erases */
        if (gp_state.screen == GP_LOOPER) {
            static uint32_t before, b_for;
            uint32_t down = feet & ~before;
            before = feet;
            if (down & KEY_FS_A)
                gp_app_foot_a();
            if (down & KEY_FS_B)
                gp_app_foot_b();
            b_for = feet == KEY_FS_B ? b_for + POLL_MS : 0;
            if (b_for >= GP_STOMP_HOLD_MS && b_for < GP_STOMP_HOLD_MS + POLL_MS)
                gp_app_foot_hold(1);
            if (down)
                redraw_whole = 1;
            if (feet)
                both = 1;                   /* spent: nothing on release, no tuner, no hold below */
            pressed_for = 0;
        }
        if (lifted && held) {
            if (pair)
                gp_app_foot_both();
            else if (!both && held == KEY_FS_A)
                gp_app_foot_a();
            else if (!both && held == KEY_FS_B)
                gp_app_foot_b();
            held = both = pair = 0;
        }
        if (gp_state.screen != screen)
            redraw_whole = 1;               /* timed with the audio running */
        tuner_run();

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
        int led_a = gp_app_led(0), led_b = gp_app_led(1);
        leds_set(quiet >= 100 ? now % 200 < 100 : led_a, code || (led_b >= 0 ? led_b : !!keys));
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
