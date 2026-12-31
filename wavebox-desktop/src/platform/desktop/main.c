/*
 * waveod-desktop: waveod as a program of a PC (x86-64, Linux or Windows), without the factory's effects: the built-in
 * blocks, the NAM captures and the user IRs, run by the pedal's own rig (model/rig.c) and edited by a page over a WebSocket (net/ws.h)
 * with the pedal's protocol. app/app.c without the screen, the panel and the USB.
 */
#define _GNU_SOURCE
#include <getopt.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "desktop.h"
#include "os.h"
#include "setup.h"
#include "storage.h"
#include "t3k.h"
#include "market.h"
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
#include "model/tempo.h"
#include "net/ws.h"
#include "platform/audio.h"
#include "platform/platform.h"
#include "platform/time.h"
#include "fw/presets.h"

#define POLL_US     2000
#define STATS_MS    50          /* the engine's peaks taken, as the pedal's screen does: the editor's meters follow */
#define REPORT_MS   10000
#define ANSWER_MS   300         /* the last answer goes out before the program ends or starts again */
#define CLOSED_MS   8000        /* without a page for this long, the web editor was closed (loading it again is shorter) */
#define PORT        8765
#define WEB_PORT    8766

static struct rig rig;
static struct settings settings;
static struct globals globals;
static volatile sig_atomic_t quit;

static void program_change(int preset) { rig_load(&rig, preset); }
static void control_change(int cc, int value) { desktop_midi_control(&rig, &globals, cc, value); }
static void midi_tempo(int bpm) {}

static void stop(int sig) { quit = 1; }

/* `path` from the root, into `out` (STORAGE_PATH): it need not exist */
static void absolute(const char *path, char *out)
{
    char here[STORAGE_PATH];
    if (os_absolute(path) || !path[0] || !getcwd(here, sizeof here))
        snprintf(out, STORAGE_PATH, "%s", path);
    else if (snprintf(out, STORAGE_PATH, "%s/%s", here, path) >= STORAGE_PATH)
        fprintf(stderr, "%s: the path is too long\n", path);
    os_from_page(out);
}

/* the folder web/ beside the program, when the editor was built into it */
static const char *web_beside(void)
{
    static char dir[1024];
    return os_beside(dir, sizeof dir, "web/index.html") || os_beside(dir, sizeof dir, "web") ? 0 : dir;
}

static void usage(void)
{
    fprintf(stderr,
            "waveod-desktop [options]     the files are chosen in the web editor and kept; the options override them\n"
            "  --store FILE           the presets and settings\n"
            "  --irs DIR, --nam DIR   folders of IRs (.wav) and NAM captures (.nam, A2-Lite)\n"
            "  --rate 48000|44100     a new store's: 48000 (the default) runs the GP-150's .vfx effects and cabinets, 44100\n"
            "                         the Matribox's blocks. A store keeps its rate\n"
            "  --import FILE.prst     48 kHz: a GP-150 preset into the store (may be repeated); the number at the start of\n"
            "                         the name is the preset it goes to\n"
            "  --factory FILE         take the factory presets from the original's firmware file into the store (once)\n"
            "  --vfx DIR              the .vfx effects in this folder (their builds for vfx-x86_64)\n"
            "  --card NAME            the ALSA card (cat /proc/asound/cards) or pcm:DEVICE; none = no sound card (the default)\n"
            "  --out-card NAME        another card to play to\n"
            "  [--in 1] [--out 1] [--periods 3] [--in-gain 1] [--out-gain 1]\n"
            "  --audio alsa|miniaudio what opens the devices: ALSA itself (the default) or miniaudio, which is being tried\n"
            "  --latency-test         play a burst, find it in the input, print how long it took, and end\n"
            "  --ws [ADDR:]PORT       the editor's WebSocket, 127.0.0.1:%d if not given\n"
            "  --ws-origin ORIGIN     the only page let in; if not given, the pages of this computer (localhost)\n"
            "  --web DIR              the web editor's files (npm run build:desktop); if not given, web/ beside the program\n"
            "  --web-port PORT        where they are served, on 127.0.0.1 (%d if not given)\n"
            "  --editor-url URL       another page in the place of the program's own\n"
            "  --no-midi              no virtual MIDI port of the GP-150\n"
            "  --no-window            the web editor is not opened, and closing it does not end the program\n",
            PORT, WEB_PORT);
    exit(2);
}

/* the program's window is the web editor's: 0 = it was closed, and not only loaded again, so the program ends. After a
   restart the page that was open comes back by itself; if it does not, it is opened */
static int page_poll(uint32_t now, const char *page)
{
    static uint32_t seen;
    static int had, opened, told;
    if (!seen || ws_ready()) {
        seen = now ? now : 1;
        had |= ws_ready();
        return 1;
    }
    if (desktop_browser_failed(0) && !told) {
        told = 1;
        fprintf(stderr, "no browser could be opened: open %s in one\n", page);
    }
    if (!had && !opened && page[0] && getenv(STORAGE_RESTARTED) && now - seen >= CLOSED_MS) {
        opened = 1;
        desktop_browser_open(page);
    }
    return !had || now - seen < CLOSED_MS;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "store", 1, 0, 's' }, { "vfx", 1, 0, 'v' }, { "card", 1, 0, 'c' }, { "in", 1, 0, 'i' }, { "periods", 1, 0, 'p' },
        { "in-gain", 1, 0, 'I' }, { "out-gain", 1, 0, 'O' }, { "ws", 1, 0, 'w' }, { "ws-origin", 1, 0, 'W' },
        { "no-window", 0, 0, 'N' }, { "out-card", 1, 0, 'C' }, { "out", 1, 0, 'o' }, { "web", 1, 0, 'd' }, { "web-port", 1, 0, 'P' }, { "editor-url", 1, 0, 'e' },
        { "factory", 1, 0, 'f' }, { "rate", 1, 0, 'r' }, { "import", 1, 0, 'm' }, { "audio", 1, 0, 'A' }, { "latency-test", 0, 0, 'L' }, { "irs", 1, 0, 'R' }, { "no-midi", 0, 0, 'n' }, { "nam", 1, 0, 'M' }, { 0, 0, 0, 0 } };
    struct desktop_audio audio = { "", "", 0, 0, 0, 3, 1.0f, 1.0f };
    static char editor[DESKTOP_URL];            /* --editor-url */
    static char kept[1024];                     /* what the web editor set */
    static struct desktop_storage files;
    os_start();
    storage_load(&files);
    snprintf(kept, sizeof kept, "%s", storage_config_file("audio"));
    if (access(kept, R_OK)) {                   /* from before: the settings beside the store */
        char beside[sizeof files.store + 8];
        snprintf(beside, sizeof beside, "%s.audio", files.store);
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--store"))
                snprintf(beside, sizeof beside, "%s.audio", argv[i + 1]);
        desktop_settings_load(beside, &audio);
    } else {
        desktop_settings_load(kept, &audio);        /* read first: an option of the command line wins */
    }
    int window = 1, midi = 1;
    const char *store = 0, *vfx = 0, *irs = 0, *nam = 0, *wsaddr = 0, *wsorigin = WS_LOCAL_PAGES;
    int wsport = PORT, webport = WEB_PORT, c;
    const char *web = 0, *factory = 0;
    static const char *import[PRESET_COUNT];
    int imports = 0, rate = 0, latency = 0;
    while ((c = getopt_long(argc, argv, "", options, 0)) != -1)
        switch (c) {
        case 's': store = optarg; break;
        case 'v': vfx = optarg; break;
        case 'f': factory = optarg; break;
        case 'R': irs = optarg; break;
        case 'M': nam = optarg; break;
        case 'm':
            if (imports < PRESET_COUNT)
                os_from_page(optarg), import[imports++] = optarg;
            break;
        case 'r':
            rate = atoi(optarg);
            if (rate != 44100 && rate != 48000)
                usage();
            break;
        case 'c':                                        /* both ways; --out-card after it for another output */
            snprintf(audio.card, sizeof audio.card, "%s", strcmp(optarg, "none") ? optarg : "");
            desktop_settings_split(&audio);
            break;
        case 'C': snprintf(audio.out_card, sizeof audio.out_card, "%s", strcmp(optarg, "none") ? optarg : ""); break;
        case 'o': audio.out = atoi(optarg) > 0 ? atoi(optarg) - 1 : 0; break;
        case 'N': window = 0; break;
        case 'n': midi = 0; break;
        case 'L': latency = 1; break;
        case 'A':
            if (strcmp(optarg, "alsa") && strcmp(optarg, "miniaudio"))
                usage();
            desktop_audio_miniaudio(optarg[0] == 'm');
            break;
        case 'e': snprintf(editor, sizeof editor, "%s", optarg); break;
        case 'i': audio.in = atoi(optarg) > 0 ? atoi(optarg) - 1 : 0; break;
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
        case 'd': web = optarg; break;
        case 'P': webport = atoi(optarg); break;
        default: usage();
        }
    if (optind != argc)
        usage();
    const struct { const char *given; char *to; } over[] = {
        { store, files.store }, { vfx, files.vfx }, { irs, files.irs }, { nam, files.nam } };
    for (unsigned i = 0; i < sizeof over / sizeof over[0]; i++)
        if (over[i].given)
            absolute(over[i].given, over[i].to);    /* the web editor may keep it, for a start from elsewhere */
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (!store && !factory)
        setup_start(!getenv(STORAGE_RESTARTED) && access(files.store, F_OK) != 0);
    /* a store chosen in the web editor opens as it is; one yet to be made takes the rate chosen with it */
    if (desktop_flash_open(files.store, rate ? rate : access(files.store, F_OK) ? files.rate : 0)) {
        if (store || !strcmp(files.store, storage_default_store()))
            return 1;
        fprintf(stderr, "opening the default store instead\n");
        snprintf(files.store, sizeof files.store, "%s", storage_default_store());
        if (desktop_flash_open(files.store, 0))
            return 1;
    }
    if (factory && desktop_flash_factory(factory))
        fprintf(stderr, "no factory presets taken\n");
    desktop_audio_options(&audio);
    if (latency)
        return desktop_latency_test();
    printf("store: %s, %d Hz\n", files.store, ext_rate);
    storage_start(&files);                      /* before the rig: its menus list them */
    if (ext_rate != 48000 && imports) {
        fprintf(stderr, "--import is of a 48 kHz store: left out\n");
        imports = 0;
    }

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
    storage_attach(&rig);
    for (int i = 0, next = 0; i < imports; i++) {
        const char *base = strrchr(import[i], '/');
        int at = atoi(base ? base + 1 : import[i]);
        at = at >= 1 && at <= PRESET_COUNT ? at - 1 : next;
        next = at + 1;
        desktop_gp150_import(&rig, import[i], at);
    }
    if (imports)
        rig_load(&rig, rig.index);
    settings_load(&settings, &rig.src);
    settings.cab_original = 0;                  /* there is no original engine here */
    settings_apply(&settings);
    globals_load(&globals, &rig.src);
    midi_init(&midi_handlers);
    rig_set_global_tempo(&rig, globals.tempo_mode ? globals.bpm : 0);
    engine_set_master(1.0f);
    if (audio_start(engine_audio)) {
        struct desktop_audio none = audio;      /* without the card: the web editor says why, and can choose another */
        none.card[0] = none.out_card[0] = 0;
        desktop_audio_options(&none);
        if (audio_start(engine_audio))
            return 1;
        desktop_audio_options(&audio);
    }
    globals_apply(&globals);
    drum_user_init(&settings, &globals);
    editor_init(&rig, &globals, &settings);
    editor_set_master(1.0f);
    window = window && os_has_screen();
    static char page[DESKTOP_URL];              /* the editor this program serves, pointed at its WebSocket */
    if (!web)
        web = web_beside();
    if (editor[0])
        snprintf(page, sizeof page, "%s", editor);
    else if (web)
        snprintf(page, sizeof page, "http://127.0.0.1:%d/?ws=ws://%s:%d/", webport,
                 !wsaddr || !strcmp(wsaddr, "0.0.0.0") ? "127.0.0.1" : wsaddr, wsport);
    if (ws_open(wsaddr, wsport, wsorigin)) {
        fprintf(stderr, "the editor's port is in use: is WaveBOX already running?\n");
        if (window)                             /* started again from a menu: the editor of the one that runs */
            desktop_browser_open(page);
        desktop_audio_end();
        return !window || desktop_browser_failed(1);
    }
    desktop_host_start(kept);
    if (midi && !desktop_midi_port_open())
        printf("MIDI port: GP-150\n");
    if (web && desktop_web_start(web, webport) && !editor[0])
        page[0] = 0;
    if (page[0])
        printf("web editor: %s\n", page);
    else
        fprintf(stderr, "there is no web editor to open (--web)\n");
    if (window && page[0] && !getenv(STORAGE_RESTARTED))
        desktop_browser_open(page);
    printf("ready: preset %d\n", rig.index + 1);

    uint32_t report_at = time_ms(), stats_at = report_at, ending = 0;
    while (!quit) {
        uint32_t now = time_ms();
        os_poll();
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
        desktop_watch(now);
        t3k_poll();
        market_poll();
        setup_poll();
        storage_poll(now);
        if (!ending && (storage_restart_wanted() || desktop_host_quit()))
            ending = now ? now : 1;
        if (ending && now - ending >= ANSWER_MS)        /* the page has its answer by then */
            quit = 1;
        if (now - stats_at >= STATS_MS) {
            struct engine_stats stats;
            stats_at = now;
            engine_stats(&stats);
        }
        if (window && !page_poll(now, page))
            quit = 1;
        ws_poll(now);
        if (now - report_at >= REPORT_MS) {
            report_at = now;
            printf("audio: %u blocks, %u late\n", (unsigned)audio_blocks(), (unsigned)audio_late_blocks());
            float peaks[DESKTOP_CHANNELS_MAX], in, out, worst;
            const int channels = desktop_audio_channel_peaks(1, peaks);
            if (channels) {
                printf("audio: input peaks (dBFS):");
                for (int i = 0; i < channels; i++)
                    printf(" %d=%.0f", i + 1, peaks[i] > 0.00001f ? 20.0 * log10(peaks[i]) : -100.0);
                if (!ws_ready()) {              /* the web editor reads (and clears) these itself */
                    desktop_audio_levels(&in, &out, &worst);
                    printf(", out=%.0f", out > 0.00001f ? 20.0 * log10(out) : -100.0);
                }
                printf("\n");
            }
        }
        usleep(POLL_US);
    }
    engine_suspend();
    desktop_audio_end();
    ext_t3k_cancel();
    market_stop();
    setup_stop();
    printf("audio: %u blocks, %u late\n", (unsigned)audio_blocks(), (unsigned)audio_late_blocks());
    if (storage_restart_wanted()) {
        setup_reset_apply();
        storage_exec(argc, argv);
    }
    return 0;
}
