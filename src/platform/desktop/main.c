/*
 * waveod-desktop: the engine as a program of a PC (x86-64 Linux), with no factory effects: the VFX installed in the store
 * (target vfx-x86_64), the NAM captures and the user IRs, edited by a page over a WebSocket (net/ws.h). The wavebox's
 * main loop (platform/linux/main.c) without the box: no serial panel, no settings screen, no real-time set-up of its own.
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include "engine/gp150/box_msgs.h"
#include "net/ws.h"
#include "platform/linux/linux.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#include "usb/usb_midi.h"

#define POLL_US   2000
#define METER_MS  50
#define PORT      8765

static volatile sig_atomic_t quit;

uint32_t time_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

void time_delay_ms(uint32_t ms) { usleep(ms * 1000u); }

void safety_feed(void) {}

void panel_log(const char *text) { (void)text; }        /* kmsg.h: there is no panel here */

void gp_fx_mute(int on)
{
    if (on)
        audio_mute(1);
    time_delay_ms(10);              /* faded out before the change, settled after it */
    if (!on)
        audio_mute(0);
}

static void stop(int sig)
{
    (void)sig;
    quit = 1;
}

static void usage(void)
{
    fprintf(stderr,
            "waveod-desktop --store FILE [--nam DIR] [--ir DIR]\n"
            "  --card NAME            the ALSA card (cat /proc/asound/cards); none = no sound card (the default)\n"
            "  [--in 1] [--out 1,2] [--periods 3] [--in-gain 1] [--out-gain 1]\n"
            "  --ws [ADDR:]PORT       the editor's WebSocket, 127.0.0.1:%d if not given\n"
            "  --ws-origin ORIGIN     the only page let in; if not given, the pages of this computer (localhost)\n",
            PORT);
    exit(2);
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "store", 1, 0, 's' }, { "nam", 1, 0, 'n' }, { "ir", 1, 0, 'r' }, { "card", 1, 0, 'c' },
        { "in", 1, 0, 'i' }, { "out", 1, 0, 'o' }, { "periods", 1, 0, 'p' }, { "in-gain", 1, 0, 'I' },
        { "out-gain", 1, 0, 'O' }, { "ws", 1, 0, 'w' }, { "ws-origin", 1, 0, 'W' }, { 0, 0, 0, 0 } };
    struct audio_options audio = { .in = 0, .out_l = 0, .out_r = 1, .periods = 3, .cpu = 0, .rt = 80,
                                   .in_gain = 1.0f, .out_gain = 1.0f, .outfill = 192, .av_gain = 1.0f };
    const char *store = 0, *nam = 0, *ir = 0, *wsaddr = 0, *wsorigin = WS_LOCAL_PAGES;
    int wsport = PORT, c;
    while ((c = getopt_long(argc, argv, "", options, 0)) != -1)
        switch (c) {
        case 's': store = optarg; break;
        case 'n': nam = optarg; break;
        case 'r': ir = optarg; break;
        case 'c': audio.card = strcmp(optarg, "none") ? optarg : 0; break;
        case 'i': audio.in = atoi(optarg) - 1; break;
        case 'o':
            if (sscanf(optarg, "%d,%d", &audio.out_l, &audio.out_r) != 2)
                usage();
            audio.out_l--, audio.out_r--;
            break;
        case 'p': audio.periods = atoi(optarg); break;
        case 'I': audio.in_gain = (float)atof(optarg); break;
        case 'O': audio.out_gain = (float)atof(optarg); break;
        case 'w': {
            char *colon = strrchr(optarg, ':');
            wsport = atoi(colon ? colon + 1 : optarg);
            if (colon) {
                *colon = 0;
                wsaddr = optarg;
            }
            if (wsport < 1 || wsport > 65535)
                usage();
            break;
        }
        case 'W': wsorigin = optarg; break;
        default: usage();
        }
    if (!store || optind != argc)
        usage();
    setvbuf(stdout, 0, _IOLBF, 0);
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    flash_open(store);
    if (nam)
        nam_scan(nam);
    if (ir)
        ir_scan(ir);
    fx_setup(1);
    audio_open(&audio);
    audio_begin();
    gp_app_init();
    if (ws_open(wsaddr, wsport, wsorigin))
        return 1;               /* without the editor there is nothing to do with it */
    box_msgs_init();
    gp_status.volume = 255;
    gp_status.audio_running = 1;
    printf("ready: preset %d\n", (int)gp_state.preset + 1);

    uint32_t meters_at = 0, report_at = time_ms();
    while (!quit) {
        uint32_t now = time_ms();
        uint8_t sysex[512];
        ws_poll(now);
        for (int n; (n = usb_midi_read(sysex, sizeof sysex)) > 0;)
            box_msgs_feed(sysex, n);
        box_msgs_poll();
        ws_poll(now);
        gp_app_keys(0, 0, 0, 0, now);       /* what goes by time: the preset in use kept for the next start */
        if (box_msgs_reload()) {            /* to list the effects installed: in place, the audio keeps going */
            fx_reload();
            box_msgs_reloaded();
        }
        if (now - meters_at >= METER_MS) {
            float in, out;
            meters_at = now;
            audio_peaks(&in, &out);
            gp_app_meters(in, out);
            gp_status.dsp = fx_load_percent();
        }
        audio_late();
        if (now - report_at >= 10000) {
            report_at = now;
            audio_report();
        }
        usleep(POLL_US);
    }
    gp_presets_settings_save();
    audio_mute(1);
    time_delay_ms(20);
    audio_end();
    audio_report();
    return 0;
}
