/* See audio_mini.h. */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "audio_mini.h"
#include "platform/audio.h"

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_ALSA
#define MA_ENABLE_PULSEAUDIO
#define MA_API static
#define MINIAUDIO_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "miniaudio.h"
#pragma GCC diagnostic pop

#define QUEUE   32                      /* blocks, a power of two */
#define READY   1                       /* blocks in the queue when the output starts taking them */
#define SLACK   8                       /* more than READY by this many: the input's clock runs ahead, they are dropped */

struct side { ma_context context; ma_device device; int has_context, has_device; };

static struct side input, output;
static mini_block engine;
static void (*prepare)(void);
static int prepared, channels_out;
static atomic_int lost, closing;
static atomic_uint late, put, taken;            /* blocks into and out of the queue */
static int flowing;                             /* the output's: the queue was filled up to READY */
static int32_t queue[QUEUE][DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];

uint32_t mini_late(void) { return atomic_load(&late); }
int mini_lost(void) { return atomic_exchange(&lost, 0); }

static void run(const int32_t *in, int32_t *out)
{
    if (!prepared) {
        prepared = 1;
        prepare();
    }
    engine(in, out);
}

static void on_input(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    static int32_t dropped[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    const unsigned at = atomic_load_explicit(&put, memory_order_relaxed);
    const int room = at - atomic_load_explicit(&taken, memory_order_acquire) < QUEUE;
    run(in, output.has_device && room ? queue[at % QUEUE] : dropped);
    if (output.has_device && room)
        atomic_store_explicit(&put, at + 1, memory_order_release);
}

static void on_output(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    if (!input.has_device) {
        run(0, out);
        return;
    }
    unsigned at = atomic_load_explicit(&taken, memory_order_relaxed);
    const unsigned have = atomic_load_explicit(&put, memory_order_acquire) - at;
    if (!have || (!flowing && have < READY)) {  /* the buffer comes silenced */
        if (flowing)
            atomic_fetch_add(&late, 1);
        flowing = 0;
        return;
    }
    if (have > READY + SLACK) {
        if (flowing)                            /* at the start it is only the time the output took to open */
            atomic_fetch_add(&late, 1);
        at += have - READY;
    }
    flowing = 1;
    memcpy(out, queue[at % QUEUE], sizeof(int32_t) * AUDIO_FRAMES * (size_t)channels_out);
    atomic_store_explicit(&taken, at + 1, memory_order_release);
}

static void on_notice(const ma_device_notification *n)
{
    if (n->type == ma_device_notification_type_stopped && !atomic_load(&closing))
        atomic_store(&lost, 1);
}

/* `card` as audio.c names it: "pulse:DEVICE" of the sound server, "pcm:DEVICE" of ALSA's (pcm:default: the system's), or a
   card's name, direct */
static ma_result open_side(struct side *s, const char *card, ma_device_type type, int channels, int periods)
{
    static const ma_backend server[] = { ma_backend_pulseaudio }, direct[] = { ma_backend_alsa };
    const int system = !strcmp(card, "pcm:default"), shared = system || !strncmp(card, "pulse:", 6);
    ma_context_config cc = ma_context_config_init();
    cc.pulse.pApplicationName = "WaveBOX";
    cc.threadPriority = ma_thread_priority_default;     /* `first` sets the engine's */
    ma_result e = ma_context_init(shared ? server : direct, 1, &cc, &s->context);
    if (e && system)
        e = ma_context_init(direct, 1, &cc, &s->context);
    if (e)
        return e;
    s->has_context = 1;
    ma_device_id id;
    memset(&id, 0, sizeof id);
    if (shared)
        snprintf(id.pulse, sizeof id.pulse, "%s", card + 6);
    else if (!strncmp(card, "pcm:", 4))
        snprintf(id.alsa, sizeof id.alsa, "%s", card + 4);
    else
        snprintf(id.alsa, sizeof id.alsa, "plughw:%s", card);
    ma_device_config c = ma_device_config_init(type);
    c.sampleRate = (ma_uint32)AUDIO_RATE;
    c.periodSizeInFrames = AUDIO_FRAMES;
    c.periods = (ma_uint32)periods;
    c.performanceProfile = ma_performance_profile_low_latency;
    c.notificationCallback = on_notice;
    c.dataCallback = type == ma_device_type_capture ? on_input : on_output;
    c.capture.format = c.playback.format = ma_format_s32;
    c.capture.channels = c.playback.channels = (ma_uint32)channels;
    c.capture.channelMixMode = c.playback.channelMixMode = ma_channel_mix_mode_simple;    /* a channel is itself, not a mix */
    c.capture.pDeviceID = c.playback.pDeviceID = system ? 0 : &id;
    e = ma_device_init(&s->context, &c, &s->device);
    s->has_device = !e;
    return e;
}

static void close_side(struct side *s)
{
    if (s->has_device)
        ma_device_uninit(&s->device);
    if (s->has_context)
        ma_context_uninit(&s->context);
    s->has_device = s->has_context = 0;
}

void mini_close(void)
{
    atomic_store(&closing, 1);
    close_side(&input);
    close_side(&output);
}

int mini_open(const struct desktop_audio *o, int ins, int outs, mini_block block, void (*first)(void), char *why, size_t size)
{
    ma_result e = MA_SUCCESS;
    int playing = 0;
    engine = block, prepare = first;
    prepared = flowing = 0;
    channels_out = outs;
    atomic_store(&put, 0), atomic_store(&taken, 0);
    atomic_store(&closing, 0), atomic_store(&lost, 0);
    if (o->card[0])                             /* its buffer only has room to be late in: the delay is a period */
        e = open_side(&input, o->card, ma_device_type_capture, ins, 8);
    if (!e && o->out_card[0]) {                 /* with the queue, o->periods blocks of delay; the device needs two */
        playing = 1;
        const int periods = o->card[0] ? o->periods - READY : o->periods;
        e = open_side(&output, o->out_card, ma_device_type_playback, outs, periods < 2 ? 2 : periods);
    }
    if (!e && input.has_device && (e = ma_device_start(&input.device)))
        playing = 0;
    if (!e && output.has_device)
        e = ma_device_start(&output.device);
    if (e) {
        snprintf(why, size, "%.90s (%s): %s", playing ? o->out_card : o->card, playing ? "output" : "input", ma_result_description(e));
        mini_close();
        return -1;
    }
    return 0;
}
