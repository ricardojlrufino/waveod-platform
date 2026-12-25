/*
 * wavebox-x32: see linux.h. The main loop of board/gp150/main.c without the pedal's controls and screen.
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include "board/gp150/bt_link.h"
#include "board/gp150/suite.h"
#include "linux.h"
#include "engine/gp150/box_msgs.h"
#include "usb/usb_midi.h"
#include "platform/linux/kmsg.h"
#include "net/ws.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"

#define POLL_US     2000
#define METER_MS    50
#define RESTART_MS  300             /* for the answer to leave */

void gp_jack(int mode) { (void)mode; }         /* no EXP / FS jack on the box */

static volatile sig_atomic_t quit;

uint32_t time_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

void time_delay_ms(uint32_t ms) { usleep(ms * 1000u); }

void safety_feed(void) {}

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

/* SIGHUP: waveboxctl changed the card in wavebox.conf; the main loop reads it, the audio thread switches */
static volatile sig_atomic_t reload_asked;

static void reload(int sig)
{
    (void)sig;
    reload_asked = 1;
}

/* real time is only given in the root cgroup (CONFIG_RT_GROUP_SCHED); the main thread stays on the audio's CPU */
static void one_cpu(int cpu)
{
    FILE *g = fopen("/sys/fs/cgroup/cgroup.procs", "w");
    if (g) {
        fprintf(g, "%d\n", getpid());
        fclose(g);
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof set, &set))
        perror("affinity");
}

/* NNN.wp (tools/wavebox/preset-converter.py) into preset NNN of the store */
static int import(char **files, int n)
{
    static uint8_t record[0x10000];
    int failed = 0;
    gp_presets_init();
    for (int i = 0; i < n; i++) {
        const char *name = strrchr(files[i], '/') ? strrchr(files[i], '/') + 1 : files[i];
        int preset = atoi(name) - 1;
        char was[PRESET_NAME_LEN + 1], is[PRESET_NAME_LEN + 1];
        FILE *f = fopen(files[i], "rb");
        int len = f ? (int)fread(record, 1, sizeof record, f) : 0;
        if (f)
            fclose(f);
        if (preset < 0 || preset >= GP_PRESETS) {
            printf("%s: no preset number in the name\n", files[i]);
            failed = 1;
            continue;
        }
        gp_presets_name(preset, was);
        int result = gp_presets_store(preset, record, len);
        gp_presets_name(preset, is);
        printf("%03d '%s' -> '%s'%s\n", preset + 1, was, is, result == GP_STORED ? "" : "  NOT written");
        failed |= result != GP_STORED;
    }
    return failed;
}

static void usage(void)
{
    fprintf(stderr,
            "wavebox-x32 --data DIR (library.bin, cabs.bin) --store FILE [--nam DIR] [--ir DIR] [--tty DEV] [--baud 921600]\n"
            "           [--ws [ADDR:]PORT [--ws-origin ORIGIN]]  waveod's editor protocol over a WebSocket (ADDR 127.0.0.1 if none)\n"
            "           [--card GP150 | --card none] [--in 2] [--out 1,2] [--periods 3] [--in-gain 1] [--out-gain 0.3]\n"
            "           [--outcard CARD [--outfill 192]]  playback on another card\n"
            "           [--av CARD]  the same sound also on this card (the box's AV), at --outfill\n"
            "           [--av-gain 1]  gain of the --av or --outcard sound, its peaks rounded off\n"
            "           [--cpu 3] [--rt 80]\n"
            "wavebox-x32 --data DIR --store FILE --import NNN.wp...   presets into the store, with no other one running\n");
    exit(2);
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "data", 1, 0, 'd' }, { "store", 1, 0, 's' }, { "nam", 1, 0, 'n' }, { "tty", 1, 0, 't' },
        { "baud", 1, 0, 'b' }, { "card", 1, 0, 'c' }, { "in", 1, 0, 'i' }, { "out", 1, 0, 'o' },
        { "periods", 1, 0, 'p' }, { "in-gain", 1, 0, 'I' }, { "out-gain", 1, 0, 'O' }, { "cpu", 1, 0, 'C' },
        { "rt", 1, 0, 'R' }, { "import", 0, 0, 'm' }, { "ir", 1, 0, 'r' },
        { "outcard", 1, 0, 'P' }, { "outfill", 1, 0, 'F' }, { "av", 1, 0, 'A' },
        { "av-gain", 1, 0, 'G' },
        { "ws", 1, 0, 'w' }, { "ws-origin", 1, 0, 'W' }, { 0, 0, 0, 0 } };
    struct audio_options audio = { .card = "GP150", .in = 1, .out_l = 0, .out_r = 1, .periods = 3, .cpu = 3,
                                   .rt = 80, .in_gain = 1.0f, .out_gain = 0.3f,
                                   .outfill = 192, .av_gain = 1.0f };
    const char *data = 0, *store = 0, *nam = 0, *ir = 0, *tty = 0, *wsaddr = 0, *wsorigin = 0;
    int wsport = 0;
    int baud = 921600, importing = 0, c;
    while ((c = getopt_long(argc, argv, "", options, 0)) != -1)
        switch (c) {
        case 'd': data = optarg; break;
        case 's': store = optarg; break;
        case 'n': nam = optarg; break;
        case 'r': ir = optarg; break;
        case 't': tty = optarg; break;
        case 'b': baud = atoi(optarg); break;
        case 'c': audio.card = strcmp(optarg, "none") ? optarg : 0; break;
        case 'P': audio.outcard = optarg; break;
        case 'A': audio.avcard = optarg; break;
        case 'F': audio.outfill = atoi(optarg); break;
        case 'G': audio.av_gain = (float)atof(optarg); break;
        case 'i': audio.in = atoi(optarg) - 1; break;
        case 'o':
            if (sscanf(optarg, "%d,%d", &audio.out_l, &audio.out_r) != 2)
                usage();
            audio.out_l--, audio.out_r--;
            break;
        case 'p': audio.periods = atoi(optarg); break;
        case 'I': audio.in_gain = (float)atof(optarg); break;
        case 'O': audio.out_gain = (float)atof(optarg); break;
        case 'C': audio.cpu = atoi(optarg); break;
        case 'R': audio.rt = atoi(optarg); break;
        case 'm': importing = 1; break;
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
#ifdef WAVEOD_A64
    if (!store)
#else
    if (!data || !store)
#endif
        usage();
    setvbuf(stdout, 0, _IOLBF, 0);
#ifndef WAVEOD_VERSION
#define WAVEOD_VERSION "dev"
#endif
    kmsg(6, "starting, version %s, audio card %s", WAVEOD_VERSION, audio.card ? audio.card : "none");
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    signal(SIGHUP, reload);
    one_cpu(audio.cpu);
    /* khugepaged collapsing the effects' memory stalls the audio for milliseconds, mlockall or not */
    if (prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0))
        perror("THP");
#ifdef WAVEOD_A64                        /* the vfx-arm64 effects (a64_fx.c): no factory library; the IRs go through ir_conv.c */
    (void)data;
    flash_open(store);
    if (nam)
        nam_scan(nam);
    if (ir)
        ir_scan(ir);
#else
    memory_init(data);
    flash_open(store);
    if (nam)
        nam_scan(nam);
    if (ir)
        ir_scan(ir);
#endif
    fx_setup(1);
    if (importing)
        return import(argv + optind, argc - optind);
    settings_init("wavebox.conf", nam);
    audio_open(&audio);
    kmsg(6, "audio opened: card %s, in %d, out %d,%d, periods %d, outfill %d",
         audio.card ? audio.card : "none", audio.in + 1, audio.out_l + 1, audio.out_r + 1, audio.periods, audio.outfill);
    if (mlockall(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT)) {
        perror("mlockall");
        kmsg(4, "mlockall failed: the audio may stall under memory pressure");
    }
    audio_begin();
    gp_app_init();
    if (tty) {
        panel_open(tty, baud);
        kmsg(6, "panel line open: %s at %d baud", tty, baud);
    }
    int editor = 0;
    if (wsport && !ws_open(wsaddr, wsport, wsorigin)) {
        editor = 1;
        kmsg(6, "editor socket on port %d", wsport);
    } else if (wsport) {
        kmsg(4, "editor socket not opened on port %d", wsport);
    }
    if (editor || tty) {
        box_msgs_init();                    /* a page, and the panel's line, both speak waveOD's group 0xF */
        editor = 1;
    }
    gp_status.volume = 255;
    gp_status.audio_running = 1;
    printf("preset %d\n", (int)gp_state.preset + 1);
    kmsg(6, "ready: preset %d", (int)gp_state.preset + 1);

    static struct bt_link link;             /* bt_suite.c asks link.c, not this */
    uint32_t meters_at = 0, report_at = time_ms(), leaving = 0;
    while (!quit) {
        uint32_t now = time_ms();
        panel_poll(now);
        if (reload_asked) {                 /* waveboxctl changed the card: the new one without a restart */
            reload_asked = 0;
            settings_reload_card();
        }
        for (int i = 0; i < 4; i++)         /* a part each; more while the port takes them */
            bt_suite_poll(&link);
        if (editor) {                       /* waveod's editor protocol (engine/gp150/box_msgs.c) over the page's socket or the panel's line */
            uint8_t sysex[512];
            ws_poll(now);
            for (int n; (n = usb_midi_read(sysex, sizeof sysex)) > 0;)
                box_msgs_feed(sysex, n);
            box_msgs_poll();
            ws_poll(now);
        }
        gp_app_keys(0, 0, 0, 0, now);       /* what goes by time: the preset in use kept for the next start */
#ifdef WAVEOD_A64
        if (suite_restart() || box_msgs_reload()) {     /* to list the effects installed: in place, the audio keeps going */
            fx_reload();
            suite_restarted();
            box_msgs_reloaded();
        }
#endif
        if (suite_restart() || box_msgs_reload()) {     /* to list the effects installed */
            if (!leaving)
                leaving = now | 1u;
            else if (now - leaving >= RESTART_MS)
                break;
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
            nam_report();
        }
        usleep(POLL_US);
    }
    gp_presets_settings_save();
    audio_mute(1);
    time_delay_ms(20);
    audio_end();
    audio_report();
    kmsg(6, "stopped%s", suite_restart() ? ", restarting for the effects list" : "");
    if (suite_restart())
        execv("/proc/self/exe", argv);
    return 0;
}
