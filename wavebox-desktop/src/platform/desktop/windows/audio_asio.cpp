/*
 * The devices through ASIO (audio_dev.h): "asio:NAME", a driver as Windows' registry has it. Needs Steinberg's ASIO SDK, which
 * is not in the repository for its licence (cmake -DASIO_SDK=FOLDER; docs/desktop.md).
 *
 * One driver records and plays, on one clock: its callback runs the engine's blocks and there is no queue. When the driver's
 * buffer is not a whole number of blocks, the output starts with the few samples of silence that make up for it. A driver is
 * an object of the thread that made it, so all but the callback happens on the main loop's, which takes its messages
 * (os_poll).
 */
#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "asiosys.h"
#include "asio.h"
#include "iasiodrv.h"
extern "C" {
#include "../audio_dev.h"
#include "platform/audio.h"
}

#define KEY         "SOFTWARE\\ASIO"
#define FRAMES_MAX  8192                        /* of a driver's buffer */
#define ROOM        (FRAMES_MAX + 2 * AUDIO_FRAMES)

static IASIO *driver;
static bool made;                               /* its buffers */
static ASIOBufferInfo buffers[2 * DESKTOP_CHANNELS_MAX];
static ASIOSampleType types[2 * DESKTOP_CHANNELS_MAX];
static int nbuffers;
static int place[2][DESKTOP_CHANNELS_MAX];      /* of each input's and output's in `buffers`; -1 = not asked for */
static ASIOCallbacks calls;                     /* the driver keeps the pointer */
static int ins, outs;
static long frames;
static bool ready_works;                        /* the driver wants to be told that the output is written */
static audio_dev_block engine;
static void (*prepare)(void);
static bool prepared;
static std::atomic<int> lost;
static std::atomic<uint32_t> late;
static LONGLONG clock_rate;
static int32_t in_wait[ROOM * DESKTOP_CHANNELS_MAX], out_wait[ROOM * DESKTOP_CHANNELS_MAX];
static long in_have, out_have;                  /* frames in them */

static int32_t of_float(double v) { return v >= 1.0 ? INT32_MAX : v <= -1.0 ? INT32_MIN : (int32_t)(v * 2147483648.0); }

/* how far to the left a sample of 32 bits goes to fill them; -1 = another kind */
static int shift_of(ASIOSampleType t)
{
    return t == ASIOSTInt32LSB ? 0 : t == ASIOSTInt32LSB24 ? 8 : t == ASIOSTInt32LSB20 ? 12 : t == ASIOSTInt32LSB18 ? 14 :
           t == ASIOSTInt32LSB16 ? 16 : -1;
}

static bool known(ASIOSampleType t)
{
    return shift_of(t) >= 0 || t == ASIOSTInt16LSB || t == ASIOSTInt24LSB || t == ASIOSTFloat32LSB || t == ASIOSTFloat64LSB;
}

static void take(int32_t *to, int step, const void *from, ASIOSampleType t, long n)
{
    const int shift = shift_of(t);
    const uint8_t *b = (const uint8_t *)from;
    for (long i = 0; i < n; i++, to += step)
        *to = shift >= 0 ? (int32_t)((uint32_t)((const int32_t *)from)[i] << shift)
            : t == ASIOSTInt16LSB ? (int32_t)((uint32_t)((const uint16_t *)from)[i] << 16)
            : t == ASIOSTInt24LSB ? (int32_t)((uint32_t)b[3 * i] << 8 | (uint32_t)b[3 * i + 1] << 16 | (uint32_t)b[3 * i + 2] << 24)
            : t == ASIOSTFloat32LSB ? of_float(((const float *)from)[i]) : of_float(((const double *)from)[i]);
}

static void give(void *to, ASIOSampleType t, const int32_t *from, int step, long n)
{
    const int shift = shift_of(t);
    uint8_t *b = (uint8_t *)to;
    for (long i = 0; i < n; i++, from += step) {
        const int32_t v = *from;
        if (shift >= 0) {
            ((int32_t *)to)[i] = v >> shift;
        } else if (t == ASIOSTInt16LSB) {
            ((int16_t *)to)[i] = (int16_t)(v >> 16);
        } else if (t == ASIOSTInt24LSB) {
            b[3 * i] = (uint8_t)(v >> 8), b[3 * i + 1] = (uint8_t)(v >> 16), b[3 * i + 2] = (uint8_t)(v >> 24);
        } else if (t == ASIOSTFloat32LSB) {
            ((float *)to)[i] = (float)v / 2147483648.0f;
        } else {
            ((double *)to)[i] = (double)v / 2147483648.0;
        }
    }
}

static void on_buffer(long half, ASIOBool)
{
    static int32_t block[AUDIO_FRAMES * DESKTOP_CHANNELS_MAX];
    LARGE_INTEGER from, to;
    QueryPerformanceCounter(&from);
    if (!prepared) {
        prepared = true;
        prepare();
    }
    for (int c = 0; c < ins; c++)
        if (place[0][c] >= 0)
            take(in_wait + in_have * ins + c, ins, buffers[place[0][c]].buffers[half], types[place[0][c]], frames);
        else
            for (long i = 0; i < frames; i++)
                in_wait[(in_have + i) * ins + c] = 0;
    in_have += frames;
    long used = 0;
    for (; in_have - used >= AUDIO_FRAMES; used += AUDIO_FRAMES, out_have += AUDIO_FRAMES) {
        memset(block, 0, sizeof block);
        engine(ins ? in_wait + used * ins : 0, block);
        if (outs)
            memcpy(out_wait + out_have * outs, block, sizeof *block * (size_t)(AUDIO_FRAMES * outs));
    }
    in_have -= used;
    memmove(in_wait, in_wait + used * ins, sizeof *in_wait * (size_t)(in_have * ins));
    for (int c = 0; c < outs; c++)
        if (place[1][c] >= 0)
            give(buffers[place[1][c]].buffers[half], types[place[1][c]], out_wait + c, outs, frames);
    out_have -= frames;
    memmove(out_wait, out_wait + frames * outs, sizeof *out_wait * (size_t)(out_have * outs));
    if (ready_works)
        driver->outputReady();
    QueryPerformanceCounter(&to);
    if ((double)(to.QuadPart - from.QuadPart) * AUDIO_RATE > (double)frames * (double)clock_rate)
        late++;
}

static ASIOTime *on_buffer_time(ASIOTime *, long half, ASIOBool direct)
{
    on_buffer(half, direct);
    return 0;
}

static void on_rate(ASIOSampleRate rate)
{
    if (rate > 0 && std::fabs(rate - AUDIO_RATE) > 1.0)
        lost = 1;                               /* opened again, at the store's */
}

static long on_message(long what, long value, void *, double *)
{
    switch (what) {
    case kAsioSelectorSupported:
        return value == kAsioEngineVersion || value == kAsioResetRequest || value == kAsioResyncRequest ||
               value == kAsioLatenciesChanged || value == kAsioBufferSizeChange || value == kAsioOverload;
    case kAsioEngineVersion:
        return 2;
    case kAsioResetRequest:                     /* its settings changed, or the card went: opened again (watch.c) */
    case kAsioBufferSizeChange:
        lost = 1;
        return 1;
    case kAsioOverload:
        late++;
        return 1;
    case kAsioResyncRequest:
    case kAsioLatenciesChanged:
        return 1;
    }
    return 0;
}

static void close_devices(void)
{
    if (!driver)
        return;
    if (made) {
        driver->stop();
        driver->disposeBuffers();
    }
    made = false;
    driver->Release();
    driver = 0;
}

/* the driver `card` names, made ready; false: `why` says so */
static bool load(const char *card, char *why, size_t size)
{
    char key[300], text[64];
    wchar_t wide[64];
    CLSID id;
    DWORD n = sizeof text;
    const char *name = card + 5;
    snprintf(key, sizeof key, KEY "\\%s", name);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, key, "CLSID", RRF_RT_REG_SZ, 0, text, &n)) {
        snprintf(why, size, "%.90s: there is no such ASIO driver", name);
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 64);
    /* a driver takes its own id for its interface's */
    if (CLSIDFromString(wide, &id) || CoCreateInstance(id, 0, CLSCTX_INPROC_SERVER, id, (void **)&driver) || !driver) {
        driver = 0;
        snprintf(why, size, "%.90s: the ASIO driver cannot be loaded", name);
        return false;
    }
    if (driver->init(GetDesktopWindow()) != ASIOTrue) {
        char said[256] = "";                    /* 124 at most, says the SDK */
        driver->getErrorMessage(said);
        snprintf(why, size, "%.60s: %.90s", name, said[0] ? said : "the device is not there");
        close_devices();
        return false;
    }
    return true;
}

static int bound(long n) { return n > DESKTOP_CHANNELS_MAX ? DESKTOP_CHANNELS_MAX : n < 0 ? 0 : (int)n; }

static int channels(const char *card, int output)
{
    static char asked[200], why[160];
    static long in, out;
    if (strncmp(card, "asio:", 5))
        return 2;
    if (!driver && strcmp(card, asked)) {       /* one that is open is not asked: it is about to be opened again */
        in = out = 2;
        if (load(card, why, sizeof why)) {
            driver->getChannels(&in, &out);
            snprintf(asked, sizeof asked, "%s", card);
        }
        close_devices();
    }
    return bound(output ? out : in) < 1 ? 1 : bound(output ? out : in);
}

/* the size the driver takes that is nearest to `want` */
static long size_near(long want, long min, long max, long preferred, long step)
{
    long best = preferred;
    if (step == -1) {
        for (long n = min; n > 0 && n <= max; n *= 2)
            if (labs(n - want) < labs(best - want))
                best = n;
    } else if (step > 0) {
        for (long n = min; n <= max; n += step)
            if (labs(n - want) < labs(best - want))
                best = n;
    }
    return best;
}

/* the buffers of the channels; all: every one, so any can be looked at, else only those in use. 0 = made, else ASIO's error */
static ASIOError make_buffers(long size, bool all, const struct desktop_audio *o)
{
    nbuffers = 0;
    for (int out = 0; out < 2; out++)
        for (int c = 0; c < DESKTOP_CHANNELS_MAX; c++) {
            const int first = out ? o->out : o->in;
            const bool used = c == (first < (out ? outs : ins) ? first : 0) || (out && c == first + 1);
            place[out][c] = -1;
            if (c >= (out ? outs : ins) || (!all && !used))
                continue;
            ASIOChannelInfo about = {};
            about.isInput = out ? ASIOFalse : ASIOTrue;
            about.channel = c;
            const ASIOError e = driver->getChannelInfo(&about);
            if (e != ASE_OK || !known(about.type)) {
                printf("asio: %s %d: samples of kind %ld, error %ld\n", out ? "output" : "input", c + 1, (long)about.type, (long)e);
                return e ? e : (ASIOError)ASE_InvalidMode;
            }
            types[nbuffers] = about.type;
            buffers[nbuffers] = {};
            buffers[nbuffers].isInput = about.isInput;
            buffers[nbuffers].channelNum = c;
            place[out][c] = nbuffers++;
        }
    frames = size;
    const ASIOError e = size > 0 && size <= FRAMES_MAX ? driver->createBuffers(buffers, nbuffers, size, &calls) : (ASIOError)ASE_InvalidMode;
    made = e == ASE_OK;
    return e;
}

/* at the engine's rate; it is set only when it is another, which some drivers answer by starting over */
static bool set_rate(void)
{
    ASIOSampleRate rate = 0;
    const ASIOError e = driver->getSampleRate(&rate);
    printf("asio: at %.0f Hz (error %ld)\n", rate, (long)e);
    if (e == ASE_OK && std::fabs(rate - AUDIO_RATE) < 1.0)
        return true;
    return driver->canSampleRate(AUDIO_RATE) == ASE_OK && driver->setSampleRate(AUDIO_RATE) == ASE_OK;
}

static long common(long a, long b) { return b ? common(b, a % b) : a; }

static int open_devices(const struct desktop_audio *o, int *in, int *out, audio_dev_block block, void (*first)(void), char *why,
                        size_t size)
{
    const char *card = o->card[0] ? o->card : o->out_card, *name = card + 5;
    long nin = 0, nout = 0, min = 0, max = 0, preferred = 0, step = 0, lin = 0, lout = 0;
    LARGE_INTEGER hz;
    if (o->card[0] && o->out_card[0] && strcmp(o->card, o->out_card)) {
        snprintf(why, size, "ASIO records and plays through one driver: choose the same for both");
        return -1;
    }
    if (!load(card, why, size))
        return -1;
    const char *what = 0;
    if (driver->getChannels(&nin, &nout) != ASE_OK || (o->card[0] && nin < 1) || (o->out_card[0] && nout < 1))
        what = "it has no channels";
    else if (!set_rate())
        what = AUDIO_RATE == 48000 ? "it does not run at 48 kHz, the store's rate" : "it does not run at 44.1 kHz, the store's rate";
    else if (driver->getBufferSize(&min, &max, &preferred, &step) != ASE_OK)
        what = "it does not say its buffers";
    ins = o->card[0] ? bound(nin) : 0, outs = o->out_card[0] ? bound(nout) : 0;
    if (what) {
        snprintf(why, size, "%.80s: %s", name, what);
        close_devices();
        return -1;
    }
    calls.bufferSwitch = on_buffer;
    calls.bufferSwitchTimeInfo = on_buffer_time;
    calls.sampleRateDidChange = on_rate;
    calls.asioMessage = on_message;
    engine = block, prepare = first, prepared = false;
    *in = ins ? ins : 2, *out = outs ? outs : 2;
    QueryPerformanceFrequency(&hz);
    clock_rate = hz.QuadPart;
    /* the driver holds two of them: one played while the other is made */
    const long want = size_near((o->periods - 1) * AUDIO_FRAMES, min, max, preferred, step);
    const struct { long size; bool all; } tries[] = { { want, true }, { preferred, true }, { preferred, false } };
    char said[256] = "";
    ASIOError e = ASE_InvalidMode;
    printf("asio: %s: %ld in, %ld out, buffers of %ld to %ld, %ld preferred, step %ld\n", name, nin, nout, min, max, preferred, step);
    for (int i = 0; i < 3 && !made; i++) {
        if (i == 1 && want == preferred)
            continue;
        if (i) {                                /* after a refusal some take nothing more: the driver from the start */
            close_devices();
            if (!load(card, why, size))
                return -1;
            set_rate();
        }
        e = make_buffers(tries[i].size, tries[i].all, o);
        said[0] = 0;
        if (e != ASE_OK)
            driver->getErrorMessage(said);
        printf("asio: %d channels, buffers of %ld: error %ld %s\n", nbuffers, tries[i].size, (long)e, said);
    }
    if (!made) {
        snprintf(why, size, "%.50s: no buffers, ASIO error %ld%s%.70s", name, (long)e, said[0] ? ": " : "", said);
        close_devices();
        return -1;
    }
    memset(out_wait, 0, sizeof out_wait);
    in_have = 0, out_have = AUDIO_FRAMES - common(frames, AUDIO_FRAMES);
    ready_works = driver->outputReady() == ASE_OK;
    driver->getLatencies(&lin, &lout);
    printf("audio: %s, buffers of %ld samples (%ld to %ld, %ld preferred); it says %ld in, %ld out\n", name, frames, min, max,
           preferred, lin, lout);
    lost = 0;
    if (driver->start() != ASE_OK) {
        snprintf(why, size, "%.80s: the driver does not start", name);
        close_devices();
        return -1;
    }
    return 0;
}

static int was_lost(void) { return lost.exchange(0); }
static uint32_t late_blocks(void) { return late; }

/* after what is in the list already */
static int cards(int, struct desktop_card *list, int max)
{
    HKEY key;
    char name[180];
    int n = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, KEY, 0, KEY_READ, &key))
        return 0;
    for (DWORD i = 0, size = sizeof name; n < max && !RegEnumKeyExA(key, i, name, &size, 0, 0, 0, 0); i++, size = sizeof name) {
        snprintf(list[n].id, sizeof list[n].id, "asio:%s", name);
        snprintf(list[n++].name, sizeof list->name, "%.100s (ASIO)", name);
    }
    RegCloseKey(key);
    return n;
}

static void names(char *out, size_t) { out[0] = 0; }

static void panel(void)
{
    if (driver)
        driver->controlPanel();
}

extern "C" const struct audio_dev audio_asio = { channels, open_devices, close_devices, was_lost, late_blocks, cards, names, panel };
