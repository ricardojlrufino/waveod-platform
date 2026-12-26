/*
 * The devices through miniaudio (audio_dev.h): Windows' own (WASAPI), and on Linux, for --audio miniaudio, ALSA and the sound
 * server. One to record from and one to play to, each on a callback of its own. The engine's block runs on the input's (the
 * output's when there is no input); what it plays goes through a queue to the output, as the two may be of different systems
 * and clocks.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "audio_dev.h"
#include "platform/audio.h"

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#ifdef _WIN32
#define MA_ENABLE_WASAPI
#define MA_COINIT_VALUE 2               /* one thread, as os_windows.c has it for ASIO */
#else
#define MA_ENABLE_ALSA
#define MA_ENABLE_PULSEAUDIO
#endif
#define MA_API static
#define MINIAUDIO_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "miniaudio.h"
#pragma GCC diagnostic pop

#define QUEUE   64                      /* blocks, a power of two */
#define SLACK   8                       /* more than `ready` by this many: the input's clock runs ahead, they are dropped */

struct side { ma_context context; ma_device device; int has_context, has_device; };

static struct side input, output;
static audio_dev_block engine;
static void (*prepare)(void);
static int prepared, channels_out;
static unsigned ready;                  /* blocks in the queue when the output starts taking them */
static atomic_int lost, closing;
static atomic_uint late, put, taken;            /* blocks into and out of the queue */
static int flowing;                             /* the output's: the queue was filled up to READY */
static int32_t queue[QUEUE][DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];

static uint32_t late_blocks(void) { return atomic_load(&late); }
static int lost_device(void) { return atomic_exchange(&lost, 0); }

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
    if (!have || (!flowing && have < ready)) {  /* the buffer comes silenced */
        if (flowing)
            atomic_fetch_add(&late, 1);
        flowing = 0;
        return;
    }
    if (have > ready + SLACK) {
        if (flowing)                            /* at the start it is only the time the output took to open */
            atomic_fetch_add(&late, 1);
        at += have - ready;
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

/* a device's name: "pcm:default" the system's; on Windows "wasapi:ID"; on Linux as ALSA's (audio_alsa.c) */
static int is_system(const char *card) { return !strcmp(card, "pcm:default"); }

#ifdef _WIN32
static ma_result open_context(const char *card, const ma_context_config *cc, ma_context *context)
{
    static const ma_backend backends[] = { ma_backend_wasapi };
    return ma_context_init(backends, 1, cc, context);
}

static void id_of(const char *card, ma_device_id *id)
{
    if (!strncmp(card, "wasapi:", 7))
        MultiByteToWideChar(CP_UTF8, 0, card + 7, -1, id->wasapi, (int)(sizeof id->wasapi / sizeof id->wasapi[0]) - 1);
}

/* for the lists: kept, as making one starts threads */
static ma_context *lists(void)
{
    static ma_context context;
    static int made;
    if (!made)
        made = ma_context_init((const ma_backend[]){ ma_backend_wasapi }, 1, 0, &context) ? -1 : 1;
    return made > 0 ? &context : 0;
}

static int channels(const char *card, int output)
{
    ma_device_id id;
    ma_device_info info;
    unsigned n = 0;
    memset(&id, 0, sizeof id);
    id_of(card, &id);
    if (!card[0] || is_system(card) || !lists() ||
        ma_context_get_device_info(lists(), output ? ma_device_type_playback : ma_device_type_capture, &id, &info))
        return 2;
    for (unsigned i = 0; i < info.nativeDataFormatCount; i++)
        if (info.nativeDataFormats[i].channels > n)
            n = info.nativeDataFormats[i].channels;
    return n < 2 ? 2 : n > DESKTOP_CHANNELS_MAX ? DESKTOP_CHANNELS_MAX : (int)n;
}

static int cards(int output, struct desktop_card *list, int max)
{
    ma_device_info *info[2];
    ma_uint32 count[2];
    int n = 0;
    list[n].id[0] = 0;
    snprintf(list[n++].name, sizeof list->name, "None");
    snprintf(list[n].id, sizeof list[n].id, "pcm:default");
    snprintf(list[n++].name, sizeof list->name, "System default");
    if (!lists() || ma_context_get_devices(lists(), &info[1], &count[1], &info[0], &count[0]))
        return n;
    for (unsigned i = 0; i < count[output] && n < max; i++, n++) {
        char id[180] = "";
        WideCharToMultiByte(CP_UTF8, 0, info[output][i].id.wasapi, -1, id, sizeof id - 1, 0, 0);
        snprintf(list[n].id, sizeof list[n].id, "wasapi:%s", id);
        snprintf(list[n].name, sizeof list[n].name, "%.100s (Windows)", info[output][i].name);
    }
    return n;
}

static void names(char *out, size_t size)
{
    size_t used = 0;
    out[0] = 0;
    for (int output = 0; output < 2; output++) {
        struct desktop_card list[DESKTOP_CARDS_MAX];
        const int n = cards(output, list, DESKTOP_CARDS_MAX);
        for (int i = 2; i < n && used < size; i++)
            used += (size_t)snprintf(out + used, size - used, "%d%.40s;", output, list[i].id + 7);
    }
}
#else
static int is_shared(const char *card) { return is_system(card) || !strncmp(card, "pulse:", 6); }

static ma_result open_context(const char *card, const ma_context_config *cc, ma_context *context)
{
    static const ma_backend server[] = { ma_backend_pulseaudio }, direct[] = { ma_backend_alsa };
    ma_result e = ma_context_init(is_shared(card) ? server : direct, 1, cc, context);
    return e && is_system(card) ? ma_context_init(direct, 1, cc, context) : e;
}

static void id_of(const char *card, ma_device_id *id)
{
    if (is_shared(card))
        snprintf(id->pulse, sizeof id->pulse, "%s", card + 6);
    else if (!strncmp(card, "pcm:", 4))
        snprintf(id->alsa, sizeof id->alsa, "%s", card + 4);
    else
        snprintf(id->alsa, sizeof id->alsa, "plughw:%s", card);
}

/* what there is is ALSA's to say */
static int channels(const char *card, int output) { return audio_alsa.channels(card, output); }
static int cards(int output, struct desktop_card *list, int max) { return audio_alsa.cards(output, list, max); }
static void names(char *out, size_t size) { audio_alsa.names(out, size); }
#endif

static ma_result open_side(struct side *s, const char *card, ma_device_type type, int channels, int periods)
{
    ma_context_config cc = ma_context_config_init();
    cc.pulse.pApplicationName = "WaveBOX";
    cc.threadPriority = ma_thread_priority_default;     /* `first` sets the engine's */
    ma_result e = open_context(card, &cc, &s->context);
    if (e)
        return e;
    s->has_context = 1;
    ma_device_id id;
    memset(&id, 0, sizeof id);
    id_of(card, &id);
    ma_device_config c = ma_device_config_init(type);
    c.sampleRate = (ma_uint32)AUDIO_RATE;
    c.periodSizeInFrames = AUDIO_FRAMES;
    c.periods = (ma_uint32)periods;
    c.performanceProfile = ma_performance_profile_low_latency;
    c.wasapi.noAutoConvertSRC = 1;              /* else Windows gives no period under 10 ms */
    c.notificationCallback = on_notice;
    c.dataCallback = type == ma_device_type_capture ? on_input : on_output;
    c.capture.format = c.playback.format = ma_format_s32;
    c.capture.channels = c.playback.channels = (ma_uint32)channels;
    c.capture.channelMixMode = c.playback.channelMixMode = ma_channel_mix_mode_simple;    /* a channel is itself, not a mix */
    c.capture.pDeviceID = c.playback.pDeviceID = is_system(card) ? 0 : &id;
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

static void close_devices(void)
{
    atomic_store(&closing, 1);
    close_side(&input);
    close_side(&output);
}

static int open_devices(const struct desktop_audio *o, int *ins, int *outs, audio_dev_block block, void (*first)(void),
                        char *why, size_t size)
{
    ma_result e = MA_SUCCESS;
    int playing = 0;
    engine = block, prepare = first;
    prepared = flowing = 0;
    *ins = channels(o->card, 0);
    channels_out = *outs = channels(o->out_card, 1);
    atomic_store(&put, 0), atomic_store(&taken, 0);
    atomic_store(&closing, 0), atomic_store(&lost, 0);
    if (o->card[0])                             /* its buffer only has room to be late in: the delay is a period */
        e = open_side(&input, o->card, ma_device_type_capture, *ins, 8);
    if (!e && o->out_card[0]) {                 /* with the queue, o->periods blocks of delay; the device needs two */
        playing = 1;
        const int periods = o->card[0] ? o->periods - 1 : o->periods;
        e = open_side(&output, o->out_card, ma_device_type_playback, *outs, periods < 2 ? 2 : periods);
    }
    /* a device moves a period at a time: the input's put that many blocks in at once, the output's take them */
    ready = 1;
    if (!e && input.has_device && output.has_device) {
        const unsigned in = (input.device.capture.internalPeriodSizeInFrames + AUDIO_FRAMES - 1) / AUDIO_FRAMES;
        const unsigned out = (output.device.playback.internalPeriodSizeInFrames + AUDIO_FRAMES - 1) / AUDIO_FRAMES;
        ready = in + out < 2 ? 1 : in + out - 1 > QUEUE - 2 * SLACK ? QUEUE - 2 * SLACK : in + out - 1;
        printf("audio: periods of %u and %u blocks, %u waiting between them\n", in, out, ready);
    }
    if (!e && input.has_device && (e = ma_device_start(&input.device)))
        playing = 0;
    if (!e && output.has_device)
        e = ma_device_start(&output.device);
    if (e) {
        snprintf(why, size, "%.90s (%s): %s", playing ? o->out_card : o->card, playing ? "output" : "input", ma_result_description(e));
        close_devices();
        return -1;
    }
    return 0;
}

const struct audio_dev audio_mini = { channels, open_devices, close_devices, lost_device, late_blocks, cards, names };
