/* The devices through ALSA itself (audio_dev.h): a card's name, direct; "pcm:DEVICE", one of ALSA's as it is; "pulse:NAME", the
   sound server's. A thread moves the blocks: it waits on the input, or on the output when there is no input. */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "audio_dev.h"
#include "platform/audio.h"

#define BUFFER_BLOCKS 16        /* the devices' buffers: room to be late in; the delay is what is kept in the output's */
#define WAIT_MS     100
#define STALL_WAITS 5           /* this many waits with nothing moving: the streams are started again */
#define RETRIES     3           /* restarts in a row at once; after them, one every RETRY_MS: a sick USB card is not hammered */
#define RETRY_MS    2000

static snd_pcm_t *cap, *play;
static int cap_channels, play_channels, periods;
static audio_dev_block engine;
static void (*prepare)(void);
static char *error;
static size_t error_size;
static pthread_t thread;
static int started;
static volatile int running, gone;
static volatile uint32_t late;

/* every channel a card has, so any of them can be chosen; 2 when it does not say (busy) */
static int channels_of(const char *card, snd_pcm_stream_t dir)
{
    char name[220];
    unsigned n = 2;
    snd_pcm_t *h;
    snd_pcm_hw_params_t *p;
    snd_pcm_hw_params_alloca(&p);
    snprintf(name, sizeof name, "hw:%s", card);
    if (snd_pcm_open(&h, name, dir, SND_PCM_NONBLOCK))
        return 2;
    if (snd_pcm_hw_params_any(h, p) < 0 || snd_pcm_hw_params_get_channels_max(p, &n) < 0)
        n = 2;
    snd_pcm_close(h);
    return n < 2 ? 2 : n > DESKTOP_CHANNELS_MAX ? DESKTOP_CHANNELS_MAX : (int)n;
}

/* 2 for none and for what is not a card's name */
static int channels(const char *card, int output)
{
    return card[0] && strncmp(card, "pcm:", 4) && strncmp(card, "pulse:", 6) ?
           channels_of(card, output ? SND_PCM_STREAM_PLAYBACK : SND_PCM_STREAM_CAPTURE) : 2;
}

/* a period of `period` frames and a roomy buffer */
static int configure_period(snd_pcm_t *h, unsigned channels, snd_pcm_uframes_t period)
{
    snd_pcm_hw_params_t *hw;
    snd_pcm_hw_params_alloca(&hw);
    unsigned rate = AUDIO_RATE;
    snd_pcm_uframes_t buffer = BUFFER_BLOCKS * AUDIO_FRAMES;
    int e;
    if ((e = snd_pcm_hw_params_any(h, hw)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_resample(h, hw, 1)) < 0 ||
        (e = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (e = snd_pcm_hw_params_set_format(h, hw, SND_PCM_FORMAT_S32_LE)) < 0 ||
        (e = snd_pcm_hw_params_set_channels(h, hw, channels)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_near(h, hw, &rate, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_period_size(h, hw, period, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_buffer_size_near(h, hw, &buffer)) < 0 ||
        (e = snd_pcm_hw_params(h, hw)) < 0)
        return e;
    return rate == AUDIO_RATE ? 0 : -EINVAL;
}

/* the smallest period from a block's 64 frames that the device takes (ALSA's rate conversion refuses some, 64 among
   them on some cards), and the output starting once it holds `periods` blocks */
static int configure(snd_pcm_t *h, snd_pcm_stream_t dir, unsigned channels)
{
    int e = -EINVAL;
    for (snd_pcm_uframes_t period = AUDIO_FRAMES; e < 0 && period <= 8 * AUDIO_FRAMES; period++)
        e = configure_period(h, channels, period);
    if (e < 0)
        return e;
    snd_pcm_sw_params_t *sw;
    snd_pcm_sw_params_alloca(&sw);
    if ((e = snd_pcm_sw_params_current(h, sw)) < 0 ||
        (e = snd_pcm_sw_params_set_avail_min(h, sw, AUDIO_FRAMES)) < 0 ||
        (e = snd_pcm_sw_params_set_start_threshold(h, sw, dir == SND_PCM_STREAM_PLAYBACK ?
                                                   (snd_pcm_uframes_t)periods * AUDIO_FRAMES : 1)) < 0)
        return e;
    return snd_pcm_sw_params(h, sw);
}

static snd_pcm_t *open_pcm(const char *card, snd_pcm_stream_t dir, int *channels)
{
    char name[256];
    snd_pcm_t *h;
    *channels = 2;
    if (!strncmp(card, "pcm:", 4))              /* a device of ALSA's as it is (pcm:default, through the desktop's mixer) */
        snprintf(name, sizeof name, "%s", card + 4);
    else if (!strncmp(card, "pulse:", 6))       /* the sound server's: it maps our two channels onto the device */
        snprintf(name, sizeof name, "pulse:DEVICE=%s", card + 6);
    else {
        snprintf(name, sizeof name, "plughw:%s", card);
        *channels = channels_of(card, dir);
    }
    int e = snd_pcm_open(&h, name, dir, 0);
    if (!e) {
        for (;;) {
            e = configure(h, dir, (unsigned)*channels);
            if (!e || *channels == 2)
                break;
            *channels = 2;                      /* a card that does not take them all at once */
        }
        if (e)
            snd_pcm_close(h);
    }
    if (e) {
        snprintf(error, error_size, "%.90s (%s): %s", name, dir == SND_PCM_STREAM_CAPTURE ? "input" : "output",
                 snd_strerror(e));
        return 0;
    }
    return h;
}

/* both streams from a clean start: the output with its delay in silence, then the input running */
static void start_streams(const int32_t *silence)
{
    if (play) {
        snd_pcm_drop(play);
        snd_pcm_prepare(play);
        for (int i = 0; i < periods; i++)
            snd_pcm_writei(play, silence, AUDIO_FRAMES);
    }
    if (cap) {
        snd_pcm_drop(cap);
        snd_pcm_prepare(cap);
        snd_pcm_start(cap);
    }
}

/* after a broken or stalled stream; `fails` counts the restarts since a block last went through */
static void restart_streams(const int32_t *silence, int *fails)
{
    late++;
    if (++*fails > RETRIES)
        for (int ms = 0; running && ms < RETRY_MS; ms += WAIT_MS)
            usleep(WAIT_MS * 1000);
    if (running)
        start_streams(silence);
}

/* waits until a block can be moved, never for long, so the thread can always be told to end. 0 = it can; -1 = the
   stream broke, stalled, or the thread is to end */
static int block_ready(snd_pcm_t *h, const char *which)
{
    for (int waits = 0; running; ) {
        snd_pcm_sframes_t n = snd_pcm_avail_update(h);
        if (n >= AUDIO_FRAMES)
            return 0;
        if (n < 0) {
            if (n == -ENODEV)
                gone = 1;
            return -1;
        }
        if (snd_pcm_wait(h, WAIT_MS) == 0 && ++waits == STALL_WAITS) {
            snprintf(error, error_size, "no audio moves on the %s device", which);
            fprintf(stderr, "audio: %s\n", error);
            return -1;
        }
    }
    return -1;
}

static void *loop(void *unused)
{
    static int32_t card_in[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES], card_out[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    static const int32_t silence[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    memset(card_out, 0, sizeof card_out);
    prepare();
    int fails = 0;
    start_streams(silence);
    while (running) {
        if (cap && (block_ready(cap, "input") || snd_pcm_readi(cap, card_in, AUDIO_FRAMES) != AUDIO_FRAMES)) {
            if (running)
                restart_streams(silence, &fails);
            continue;
        }
        engine(cap ? card_in : 0, card_out);
        if (play) {
            if (block_ready(play, "output") || snd_pcm_writei(play, card_out, AUDIO_FRAMES) != AUDIO_FRAMES) {
                if (running)
                    restart_streams(silence, &fails);
            } else {
                fails = 0;
                if (error[0])
                    error[0] = 0;               /* it came back */
            }
        }
    }
    return 0;
}

static void close_devices(void)
{
    running = 0;
    if (started)
        pthread_join(thread, 0);
    started = 0;
    if (cap)
        snd_pcm_close(cap);
    if (play)
        snd_pcm_close(play);
    cap = play = 0;
}

static int open_devices(const struct desktop_audio *o, int *ins, int *outs, audio_dev_block block, void (*first)(void),
                        char *why, size_t size)
{
    engine = block, prepare = first, error = why, error_size = size;
    periods = o->periods;
    if ((o->card[0] && !(cap = open_pcm(o->card, SND_PCM_STREAM_CAPTURE, &cap_channels))) ||
        (o->out_card[0] && !(play = open_pcm(o->out_card, SND_PCM_STREAM_PLAYBACK, &play_channels)))) {
        close_devices();
        return -1;
    }
    *ins = cap ? cap_channels : 2;
    *outs = play ? play_channels : 2;
    running = 1;
    started = !pthread_create(&thread, 0, loop, 0);
    if (!started)
        close_devices();
    return started ? 0 : -1;
}

static int lost(void)
{
    const int was = gone;
    gone = 0;
    return was;
}

static uint32_t late_blocks(void) { return late; }

/* the sound server's devices of one direction, from pactl: their names and descriptions */
struct device { char name[96], about[96]; };

static int devices(const char *what, struct device *d, int max)
{
    char command[64], line[512], name[96] = "";
    int n = 0;
    snprintf(command, sizeof command, "LC_ALL=C pactl list %s 2>/dev/null", what);
    FILE *p = popen(command, "r");
    while (p && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "\tName: ", 7)) {
            snprintf(name, sizeof name, "%.95s", line + 7);
        } else if (!strncmp(line, "\tDescription: ", 14) && name[0] && n < max && !strstr(name, ".monitor")) {
            snprintf(d[n].name, sizeof d[n].name, "%s", name);
            snprintf(d[n++].about, sizeof d->about, "%.95s", line + 14);
        }
    }
    if (p)
        pclose(p);
    return n;
}

static int cards(int output, struct desktop_card *list, int max)
{
    const snd_pcm_stream_t dir = output ? SND_PCM_STREAM_PLAYBACK : SND_PCM_STREAM_CAPTURE;
    int n = 0, index = -1;
    list[n].id[0] = 0;
    snprintf(list[n++].name, sizeof list->name, "None");
    snprintf(list[n].id, sizeof list[n].id, "pcm:default");
    snprintf(list[n++].name, sizeof list->name, "System default (sound server)");
    while (n < max && !snd_card_next(&index) && index >= 0) {
        char ctl[16];
        snd_ctl_t *h;
        snd_ctl_card_info_t *info;
        snd_pcm_info_t *pcm;
        snd_ctl_card_info_alloca(&info);
        snd_pcm_info_alloca(&pcm);
        snprintf(ctl, sizeof ctl, "hw:%d", index);
        if (snd_ctl_open(&h, ctl, 0))
            continue;
        int device = -1, has = 0;               /* plughw:CARD is its device 0: the card must record (play) there */
        snd_pcm_info_set_device(pcm, 0);
        snd_pcm_info_set_stream(pcm, dir);
        has = !snd_ctl_pcm_next_device(h, &device) && device == 0 && !snd_ctl_pcm_info(h, pcm);
        if (has && !snd_ctl_card_info(h, info)) {
            snprintf(list[n].id, sizeof list[n].id, "%s", snd_ctl_card_info_get_id(info));
            snprintf(list[n++].name, sizeof list->name, "%s (direct)", snd_ctl_card_info_get_name(info));
        }
        snd_ctl_close(h);
    }
    struct device server[DESKTOP_CARDS_MAX];
    int count = devices(output ? "sinks" : "sources", server, DESKTOP_CARDS_MAX);
    for (int i = 0; i < count && n < max; i++, n++) {
        snprintf(list[n].id, sizeof list->id, "pulse:%.95s", server[i].name);
        snprintf(list[n].name, sizeof list->name, "%.80s (shared, sound server)", server[i].about);
    }
    return n;
}

static void names(char *out, size_t size)
{
    size_t used = 0;
    out[0] = 0;
    for (int card = -1; !snd_card_next(&card) && card >= 0;) {
        char *name = 0;
        if (!snd_card_get_name(card, &name) && used < size)
            used += (size_t)snprintf(out + used, size - used, "%d:%s;", card, name);
        free(name);
    }
}

const struct audio_dev audio_alsa = { channels, open_devices, close_devices, lost, late_blocks, cards, names };
