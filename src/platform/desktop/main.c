/*
 * waveod-desktop: waveod as a program of a PC (x86-64 Linux), without the factory's effects: the built-in blocks, the NAM
 * captures and the user IRs, run by the pedal's own rig (model/rig.c) and edited by a page over a WebSocket (net/ws.h)
 * with the pedal's protocol. app/app.c without the screen, the panel and the USB.
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "desktop.h"
#include "editor/editor.h"
#include "engine/audio_engine.h"
#include "engine/drums.h"
#include "engine/latency.h"
#include "engine/looper.h"
#include "engine/pools.h"
#include "midi/midi.h"
#include "model/drum_user.h"
#include "model/globals.h"
#include "model/modulation.h"
#include "model/rig.h"
#include "model/settings.h"
#include "model/sysmon.h"
#include "net/ws.h"
#include "platform/audio.h"
#include "platform/platform.h"
#include "platform/time.h"

#define POLL_US     2000
#define REPORT_MS   10000
#define PORT        8765

static struct rig rig;
static struct settings settings;
static struct globals globals;
static volatile sig_atomic_t quit;

static void program_change(int preset) { rig_load(&rig, preset); }
static void control_change(int cc, int value) {}
static void midi_tempo(int bpm) {}

static void stop(int sig) { quit = 1; }

static void usage(void)
{
    fprintf(stderr,
            "waveod-desktop --store FILE [--vfx DIR]\n"
            "  --vfx DIR              the .vfx effects in this folder (their builds for vfx-x86_64)\n"
            "  --card NAME            the ALSA card (cat /proc/asound/cards) or pcm:DEVICE; none = no sound card (the default)\n"
            "  [--in 1] [--periods 3] [--in-gain 1] [--out-gain 1]\n"
            "  --ws [ADDR:]PORT       the editor's WebSocket, 127.0.0.1:%d if not given\n"
            "  --ws-origin ORIGIN     the only page let in; if not given, the pages of this computer (localhost)\n"
            "  --editor-url URL       the web editor the window's button opens\n"
            "  --no-window            without the window of the audio settings\n",
            PORT);
    exit(2);
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "store", 1, 0, 's' }, { "vfx", 1, 0, 'v' }, { "card", 1, 0, 'c' }, { "in", 1, 0, 'i' }, { "periods", 1, 0, 'p' },
        { "in-gain", 1, 0, 'I' }, { "out-gain", 1, 0, 'O' }, { "ws", 1, 0, 'w' }, { "ws-origin", 1, 0, 'W' },
        { "no-window", 0, 0, 'N' }, { "editor-url", 1, 0, 'e' },
        { 0, 0, 0, 0 } };
    struct desktop_audio audio = { "", 0, 3, 1.0f, 1.0f };
    static char editor[DESKTOP_URL];
    static char kept[1024];                     /* what the window set, beside the store */
    for (int i = 1; i + 1 < argc; i++)          /* read first: an option given on the command line wins */
        if (!strcmp(argv[i], "--store")) {
            snprintf(kept, sizeof kept, "%s.audio", argv[i + 1]);
            desktop_settings_load(kept, &audio, editor);
        }
    int window = 1;
    const char *store = 0, *vfx = 0, *wsaddr = 0, *wsorigin = WS_LOCAL_PAGES;
    int wsport = PORT, c;
    while ((c = getopt_long(argc, argv, "", options, 0)) != -1)
        switch (c) {
        case 's': store = optarg; break;
        case 'v': vfx = optarg; break;
        case 'c': snprintf(audio.card, sizeof audio.card, "%s", strcmp(optarg, "none") ? optarg : ""); break;
        case 'N': window = 0; break;
        case 'e': snprintf(editor, sizeof editor, "%s", optarg); break;
        case 'i': audio.in = atoi(optarg) == 2; break;
        case 'p': audio.periods = atoi(optarg) < DESKTOP_PERIODS_MIN ? DESKTOP_PERIODS_MIN : atoi(optarg); break;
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
    if (!kept[0])                               /* --store=FILE */
        snprintf(kept, sizeof kept, "%s.audio", store);
    setvbuf(stdout, 0, _IOLBF, 0);
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (desktop_flash_open(store))
        return 1;
    desktop_audio_options(&audio);
    if (vfx)
        desktop_vfx_scan(vfx);                  /* before the rig: its menus list them */

    static const struct midi_handlers midi_handlers = { program_change, control_change, midi_tempo, editor_feed };
    pools_init();
    engine_init(&rig.chain, plat_core_hz());
    looper_init();
    drums_init(plat_drum_pack());
    rig.globals = &globals;
    if (rig_init(&rig, RIG_AVOID_NONE) < 0) {
        fprintf(stderr, "no effect library\n");
        return 1;
    }
    settings_load(&settings, &rig.src);
    settings.cab_original = 0;                  /* there is no original engine here */
    settings_apply(&settings);
    globals_load(&globals, &rig.src);
    midi_init(&midi_handlers);
    rig_set_global_tempo(&rig, globals.tempo_mode ? globals.bpm : 0);
    engine_set_master(1.0f);
    if (audio_start(engine_audio)) {
        struct desktop_audio none = audio;      /* without the card: the window says why, and can choose another */
        none.card[0] = 0;
        desktop_audio_options(&none);
        if (audio_start(engine_audio))
            return 1;
        desktop_audio_options(&audio);
    }
    globals_apply(&globals);
    drum_user_init(&settings, &globals);
    editor_init(&rig, &globals, &settings);
    editor_set_master(1.0f);
    if (ws_open(wsaddr, wsport, wsorigin)) {
        desktop_audio_end();
        return 1;                               /* without the editor there is nothing to do with it */
    }
    if (window)
        window = !desktop_window_open(kept, editor);
    printf("ready: preset %d\n", rig.index + 1);

    uint32_t report_at = time_ms();
    while (!quit) {
        uint32_t now = time_ms();
        ws_poll(now);
        midi_set_tempo(rig_tempo(&rig));
        midi_poll();
        editor_poll();
        globals_poll(&globals, &rig.src);
        settings_poll(&settings, &rig.src);
        latency_poll();
        chain_poll(&rig.chain);
        modulation_poll(&rig);
        sysmon_poll();
        if (window && !desktop_window_poll())
            quit = 1;                           /* closed: the program ends */
        ws_poll(now);
        if (now - report_at >= REPORT_MS) {
            report_at = now;
            printf("audio: %u blocks, %u late\n", (unsigned)audio_blocks(), (unsigned)audio_late_blocks());
        }
        usleep(POLL_US);
    }
    engine_suspend();
    desktop_audio_end();
    printf("audio: %u blocks, %u late\n", (unsigned)audio_blocks(), (unsigned)audio_late_blocks());
    return 0;
}
