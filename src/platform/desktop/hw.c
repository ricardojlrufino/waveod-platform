/*
 * What a PC does not have (the screen, the panel, the pedal's MIDI and USB, the watchdogs, the core clock), the clock,
 * and the editor's MIDI port, which is the WebSocket (net/ws.h).
 */
#define _GNU_SOURCE
#include <time.h>
#include "input/input.h"
#include "input/remote.h"
#include "net/ws.h"
#include "platform/clocks.h"
#include "platform/display.h"
#include "platform/midi_hw.h"
#include "platform/platform.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "ui/ui.h"
#include "usb/usb_audio.h"
#include "usb/usb_device.h"
#include "usb/usb_midi.h"

#define CORE_HZ 1000000000u             /* time_cycles counts nanoseconds */

static uint64_t ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

uint32_t time_ms(void) { return (uint32_t)(ns() / 1000000u); }
uint32_t time_cycles(void) { return (uint32_t)ns(); }
uint32_t plat_core_hz(void) { return CORE_HZ; }
uint32_t plat_boot_core_hz(void) { return CORE_HZ; }
uint32_t plat_set_core_mhz(uint32_t mhz, void (*running)(uint32_t hz)) { return CORE_HZ; }
int plat_cpu_temp(void) { return 0; }
int plat_temp_panic(int tenths) { return 0; }
void plat_enter_bootloader(uint32_t delay_ms) {}
const void *plat_drum_pack(void) { return 0; }
void plat_clock_diag(char *out, unsigned size) { if (size) out[0] = 0; }
int plat_clock_regs(uint32_t *addr, uint32_t *boot, uint32_t *now, int max) { return 0; }
void cpu_dcache_flush(void) {}

volatile uint8_t safety_slot_main = SAFETY_NONE, safety_slot_audio = SAFETY_NONE;
void safety_feed(void) {}
void safety_note_preset(int index) {}
void safety_note_clock(int choice) {}

int midi_uart_read(uint8_t *buf, int max) { return 0; }
int midi_uart_write(const uint8_t *msg, int len) { return 0; }
void midi_uart_clock(void) {}
void midi_hw_init(void) {}
void midi_timer_start(uint32_t first_us, uint32_t (*fn)(void)) {}

int usb_midi_ready(void) { return ws_ready(); }
int usb_midi_read(uint8_t *buf, int max) { return ws_read(buf, max); }
int usb_midi_write(const uint8_t *msg, int len) { return ws_write(msg, len); }
int usb_midi_tx_free(void) { return ws_tx_free(); }
uint32_t usb_midi_tx_stalled_ms(void) { return 0; }
void usb_midi_clock(void) {}
int usb_audio_return_live(void) { return 0; }     /* no USB Loop: there is no computer on the other side */
void usb_device_set_mode(enum usb_mode mode) {}
int usb_audio_play(float *frames, int n) { return 0; }
void usb_audio_record(const float *frames, int n) {}

void display_backlight(unsigned percent) {}
int input_pot_raw(int pot, int physical) { return 4095; }
void remote_set(uint32_t buttons, const int32_t turn[ENC_COUNT], int touch, int x, int y,
                const uint16_t pot[POT_COUNT]) {}
const uint32_t *ui_screen(void)
{
    static uint32_t blank[480 * 272];
    return blank;
}
