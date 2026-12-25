/*
 * Audio of the GP-150, through one factory effect, set up as the V1.1.1 start-up trace:
 *   - input converter (clock master) at 0x10 or 0x13, as the original probes for it, and ES8156 DAC (0x08) on the
 *     software I2C bus GPIO3[4] / GPIO3[5];
 *   - SAI1 as a clock slave, RX on three data lines (6 words a frame), TX on one (2 words a frame);
 *   - eDMA channel 10 <- RX, channel 26 -> TX, ping-pong buffers of 2 x 64 frames (IRQ 10).
 * RX words 0 and 3 are the guitar at two gains, word 3 ten times word 0. Input stage as the original's (0x1e4a0):
 * DC removed from both, then word 3 / 10.01 for small signals, crossing over to word 0 before word 3 clips.
 * The mono result goes through the effect (fx.c) to both outputs, at the VOL knob's gain: linear, 0 dB at the
 * top and approached in steps of 0.0004 a sample, as the original.
 * RX words 1 / 4 and 2 / 5 are two stereo inputs (left / right) from outside, the Bluetooth audio among them: the
 * original adds both pairs to the outputs after the effects, before the volume (0x1eb14). Here at unity gain.
 *
 * USB audio (usb/usb_audio.h; 8-In 6-Out, usb.c): recording 1 / 2 the guitar, 3 / 4 the effect's output, 5 / 6 the
 * final mix (all before the volume), 7 / 8 the USB loop's send, which is the guitar before the effect. Playback 1 / 2
 * join the outputs after the effect, like the RX inputs above; playback 3 (re-amping) joins the guitar at the chain's
 * input. Playback 5 / 6, the loop's return, are used only by a USB Loop block in the chain (fx.c, audio_loop_insert): at
 * its place the send is taken and, while the computer streams the return (the NAM on a computer), it replaces the signal,
 * the pedal's own blocks after it going on as usual. With no USB Loop block the return is ignored and the guitar goes in
 * as always. The loop's channels are at unity: a plugin sets its level.
 */
#include "dsp/global_eq.h"
#include "engine/looper.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_eq.h"
#include "board/gp150/board.h"
#include "board/gp150/board_v111.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "engine/audio_engine.h"
#include "platform/time.h"
#include "usb/usb_audio.h"

#define FRAMES   64
#define IN_W     6
#define OUT_W    2
#define RX_LEN   (2 * FRAMES * IN_W)
#define TX_LEN   (2 * FRAMES * OUT_W)
#define RX_CH    10
#define TX_CH    26

#define ADC_A    0x10
#define ADC_B    0x13
#define DAC      0x08

#define SAI_ENABLED     (1u << 31)
#define SAI_FIFO_RESET  (1u << 25)
#define SAI_FLAGS       (7u << 18)
#define SAI_DMA         1u

#define SCALE    980586112.0f           /* int32 per unit of the effects, as the original */
#define DC_RATE      1.1337868e-05f     /* the input stage's constants, as the original */
#define GAIN_RATIO   10.01f
#define ENV_RELEASE  0.9996f
#define CROSS_FROM   154464346.0f       /* envelope of word 0 where word 0 starts to take over */
#define CROSS_SPAN   19308032.0f
#define CLIP         2.19f              /* the original's output limit, in effect units */
#define RAMP         0.01f              /* per sample: about 2 ms */
#define VOL_STEP     0.0004f            /* per sample, as the original (0x1ebbc) */
#define TUNER_RING   2048               /* guitar samples at 24 kHz for the tuner (85 ms) */

__attribute__((section(".dma_buffers"), aligned(32))) static int32_t rx_buf[RX_LEN];
__attribute__((section(".dma_buffers"), aligned(32))) static int32_t tx_buf[TX_LEN];

static const struct i2c_bus codec_bus = { .scl_gpio = GPIO3, .scl = 4, .sda_gpio = GPIO3, .sda = 5, .half_us = 5 };

static volatile uint32_t blocks;
static volatile int running, muted, mono_r;
static volatile float volume;                       /* wanted output gain */
static struct global_eq eq;              /* all zeros is its start (global_eq_init) */
static volatile float peak_in, peak_out;            /* in effect units, for the screen's meters */
static volatile int tuner_feed, tuner_mute;
static volatile uint32_t tuner_head;                /* written by the interrupt */
static uint32_t tuner_tail;                         /* read by the main loop */
static float tuner_ring[TUNER_RING];
/* not on the stack, nor in the OCRAM (full): the SDRAM's, zeroed at start-up like the rest of .sdram_bss */
static __attribute__((section(".sdram_bss"))) float usb_play[USB_PLAY_CHANNELS * FRAMES];
static __attribute__((section(".sdram_bss"))) float usb_rec[USB_REC_CHANNELS * FRAMES];

/* The USB Loop block (fx.c) at its place in the chain: the send (recording 7 / 8) is what reaches it, and while the
 * computer streams the return (playback 5 / 6) it takes the signal's place, `mix` of it (0..100, the block's knob). */
void audio_loop_insert(float *io, int frames, float mix)
{
    float m = mix < 0.0f ? 0.0f : mix > 100.0f ? 1.0f : mix / 100.0f;
    int live = usb_audio_return_live();
    for (int i = 0; i < frames; i++) {
        float *r = usb_rec + USB_REC_CHANNELS * i + USB_REC_SEND;
        r[0] = io[2 * i] * SCALE;
        r[1] = io[2 * i + 1] * SCALE;
        if (live) {
            const float *u = usb_play + USB_PLAY_CHANNELS * i + USB_PLAY_RETURN;
            io[2 * i] += (u[0] / SCALE - io[2 * i]) * m;
            io[2 * i + 1] += (u[1] / SCALE - io[2 * i + 1]) * m;
        }
    }
}

void audio_peaks(float *in, float *out)
{
    *in = peak_in / (2147483648.0f / SCALE);
    *out = peak_out / (2147483648.0f / SCALE);
    peak_in = peak_out = 0.0f;
}

void audio_set_volume(uint32_t v) { volume = v >= 2 ? (float)v / 255.0f : 0.0f; }     /* under 0.005: off */

/* silence faded in and out around an effect change */
void audio_mute(int on) { muted = on; }

void audio_set_mono(int on) { mono_r = on; }

uint32_t audio_blocks(void) { return blocks; }

/* what model/tuner.c asks of the engine */
void engine_set_mute(int on) { tuner_mute = on; }

void engine_tuner_feed(int on)
{
    tuner_tail = tuner_head;
    tuner_feed = on != 0;
}

int engine_tuner_gap(void) { return 0; }   /* asked for the strummed reading only, which is off */

int engine_tuner_read(float *dst, int max)
{
    uint32_t head = tuner_head;
    int n = 0;
    if (head - tuner_tail > TUNER_RING)             /* the reader fell behind: keep the newest */
        tuner_tail = head - TUNER_RING;
    while (tuner_tail != head && n < max)
        dst[n++] = tuner_ring[tuner_tail++ & (TUNER_RING - 1)];
    return n;
}

/* The analog outputs, as the original's task every 10 ms (0xcbb0) switches them: while GPIO1.22 reads high,
 * GPIO1.27 low 0.4 s later and GPIO2.5 high 1.9 s after that; GPIO1.22 low: GPIO1.27 high again at once.
 * With GPIO1.27 left high the headphones play only the difference between left and right (heard on the pedal).
 * Returns whether the outputs are released. */
int audio_outputs_poll(void)
{
    static int count, released;
    if (!(R32(GPIO1 + 8) >> 22 & 1u)) {
        gpio_write(GPIO1, 27, 1);
        released = count = 0;
    } else if (!released) {
        if (++count >= 40) {
            gpio_write(GPIO1, 27, 0);
            released = 1;
            count = 0;
        }
    } else if (count < 190 && ++count == 190) {
        gpio_write(GPIO2, 5, 1);
    }
    return released;
}

/* also on a crash: zeros to the DAC, the analog outputs muted and the other outputs the original raised at
 * start-up back low, last first */
void audio_silence(void)
{
    running = 0;
    for (int i = 0; i < TX_LEN; i++)
        tx_buf[i] = 0;
    for (int i = (int)(sizeof gpio_high_v111 / sizeof gpio_high_v111[0]) - 1; i >= 0; i--)
        gpio_write(gpio_high_v111[i][0], (int)gpio_high_v111[i][1], 0);
    gpio_write(GPIO2, 5, 0);
    gpio_write(GPIO1, 27, 1);                       /* high = muted */
}

/* before a wanted restart: the DAC volume to the bottom too (ES8156 register 0x14) */
void audio_stop(void)
{
    static const uint8_t volume_off[2] = { 0x14, 0x00 };
    running = 0;
    for (int i = 0; i < TX_LEN; i++)
        tx_buf[i] = 0;
    time_delay_ms(5);
    i2c_write(&codec_bus, DAC, volume_off, 2);
    time_delay_ms(5);
    audio_silence();
    time_delay_ms(100);
}

void audio_irq(void)
{
    uint32_t flags = R32(DMA0_INT);
    R8(DMA0_CINT) = TX_CH;
    if (!(flags & (1u << RX_CH)))
        return;
    R8(DMA0_CINT) = RX_CH;
    /* CITER counts down: still in the first half means the second half has just been filled */
    int half = R16(DMA_TCD(RX_CH) + 0x16) > FRAMES * IN_W ? 1 : 0;
    const int32_t *in = rx_buf + half * FRAMES * IN_W;
    int32_t *out = tx_buf + half * FRAMES * OUT_W;
    static float dc0, dc3, env, gain, fade = 1.0f;
    float io[OUT_W * FRAMES], aux[OUT_W * FRAMES], ext[OUT_W * FRAMES];
    usb_audio_play(usb_play, FRAMES);
    for (int i = 0; i < FRAMES; i++) {
        float x0 = (float)in[IN_W * i], x3 = (float)in[IN_W * i + 3];
        dc0 = dc0 * (1.0f - DC_RATE) + x0 * DC_RATE;
        dc3 = dc3 * (1.0f - DC_RATE) + x3 * DC_RATE;
        x0 -= dc0;
        x3 -= dc3;
        float level = x0 < 0.0f ? -x0 : x0;
        env *= ENV_RELEASE;
        if (level > env)
            env = level;
        float k = (env - CROSS_FROM) / CROSS_SPAN;
        k = k < 0.0f ? 0.0f : k > 1.0f ? 1.0f : k;
        float x = (x3 / GAIN_RATIO * (1.0f - k) + x0 * k) / SCALE;
        io[2 * i] = io[2 * i + 1] = aux[2 * i] = aux[2 * i + 1] = x;
        const float *u = usb_play + USB_PLAY_CHANNELS * i;
        float reamp = u[USB_PLAY_REAMP] / SCALE;                             /* playback 3: with the guitar into the chain */
        io[2 * i] += reamp;
        io[2 * i + 1] += reamp;
        aux[2 * i] += reamp;                                                 /* the gate and the tuner hear it too */
        aux[2 * i + 1] += reamp;
        for (int c = 0; c < OUT_W; c++)
            ext[OUT_W * i + c] = ((float)in[IN_W * i + 3 * c + 1] + (float)in[IN_W * i + 3 * c + 2]) / SCALE;
        float *r = usb_rec + USB_REC_CHANNELS * i;
        r[0] = r[1] = r[USB_REC_SEND] = r[USB_REC_SEND + 1] = x * SCALE;     /* the guitar; the loop's send */
        r[2] = r[3] = r[4] = r[5] = 0.0f;                                    /* the outputs', below, if running */
        for (int c = 0; c < OUT_W; c++)
            ext[OUT_W * i + c] += u[c] / SCALE;                              /* playback 1 / 2, after the effect */
        float a = x < 0.0f ? -x : x;
        if (a > peak_in)
            peak_in = a;
    }
    if (tuner_feed) {                               /* the guitar before the chain, 2:1 */
        uint32_t head = tuner_head;
        for (int i = 0; i < FRAMES; i += 2)
            tuner_ring[head++ & (TUNER_RING - 1)] = 0.5f * (aux[2 * i] + aux[2 * i + 2]);
        tuner_head = head;
    }
    if (running) {
        looper_block(aux, FRAMES);
        looper_process(io, FRAMES, LOOP_PRE);
        fx_process(io, aux);
        looper_process(io, FRAMES, LOOP_POST);
        global_eq_process(&eq, io, FRAMES, gp_eq.p, (int)gp_eq.on);  /* not on what comes from outside */
        float wanted = volume;
        for (int i = 0; i < FRAMES; i++) {
            gain = wanted > gain + VOL_STEP ? gain + VOL_STEP : wanted < gain - VOL_STEP ? gain - VOL_STEP : wanted;
            for (int c = 0; c < OUT_W; c++) {
                float v = io[OUT_W * i + c];
                if (v != v)
                    v = 0.0f;
                fade += ((muted || tuner_mute ? 0.0f : 1.0f) - fade) * RAMP;
                float processed = v * fade;
                v = processed + ext[OUT_W * i + c];             /* an effect change does not cut the music */
                v = v > CLIP ? CLIP : v < -CLIP ? -CLIP : v;
                if (!(gp_state.usb_dry & (1 << c)))             /* recording 1 / 2 wet (GLOBAL > USB AUDIO) */
                    usb_rec[USB_REC_CHANNELS * i + c] = processed * SCALE;
                usb_rec[USB_REC_CHANNELS * i + 2 + c] = processed * SCALE;   /* recording 3 / 4 and 5 / 6 */
                usb_rec[USB_REC_CHANNELS * i + 4 + c] = v * SCALE;
                v *= gain;
                if (v > peak_out || -v > peak_out)
                    peak_out = v < 0.0f ? -v : v;
                out[OUT_W * i + c] = (int32_t)(v * SCALE);
            }
            if (mono_r)                                         /* as the original (0x1ec4a) */
                out[OUT_W * i + 1] = out[OUT_W * i];
        }
    }
    usb_audio_record(usb_rec, FRAMES);
    blocks++;
}

static void dma_setup(void)
{
    R32(DMA0_ERQ) = 0;
    R32(DMA0_CR) = 0x482u;                      /* minor loop mapping, halt on error, group 1 above group 0 */
    R8(DMA0_CR + 0x1e) = 0x40u;                 /* CERR: clear all errors */
    R32(DMA0_INT) = 0xffffffffu;
    R32(DMA0_ERR) = 0xffffffffu;
    for (int i = 0; i < RX_LEN; i++)
        rx_buf[i] = 0;
    for (int i = 0; i < TX_LEN; i++)
        tx_buf[i] = 0;

    R32(DMAMUX(RX_CH)) = 0x13u;                 /* SAI1 RX request */
    R32(DMAMUX(RX_CH)) = 0x80000013u;
    uint32_t t = DMA_TCD(RX_CH);
    R32(t + 0x00) = SAI1_RDR0;
    R16(t + 0x04) = 0;
    R16(t + 0x06) = 0x0202u;                    /* 32-bit transfers */
    R32(t + 0x08) = 4;
    R32(t + 0x0c) = 0;
    R32(t + 0x10) = (uint32_t)(uintptr_t)rx_buf;
    R16(t + 0x14) = 4;
    R16(t + 0x16) = RX_LEN;
    R32(t + 0x18) = (uint32_t)-(RX_LEN * 4);
    R16(t + 0x1c) = 6;                          /* interrupt at half and at the end */
    R16(t + 0x1e) = RX_LEN;
    R8(DMA0_SERQ) = RX_CH;

    R32(DMAMUX(TX_CH)) = 0x14u;                 /* SAI1 TX request */
    R32(DMAMUX(TX_CH)) = 0x80000014u;
    t = DMA_TCD(TX_CH);
    R32(t + 0x00) = (uint32_t)(uintptr_t)tx_buf;
    R16(t + 0x04) = 4;
    R16(t + 0x06) = 0x0202u;
    R32(t + 0x08) = 4;
    R32(t + 0x0c) = (uint32_t)-(TX_LEN * 4);
    R32(t + 0x10) = SAI1_TDR0;
    R16(t + 0x14) = 0;
    R16(t + 0x16) = TX_LEN;
    R32(t + 0x18) = 0;
    R16(t + 0x1c) = 6;
    R16(t + 0x1e) = TX_LEN;
    R8(DMA0_SERQ) = TX_CH;
}

/* returns the writes never acknowledged */
static int codec_write(uint8_t address, const uint8_t table[][2], unsigned n)
{
    int failed = 0;
    for (unsigned i = 0; i < n; i++) {
        int ok = 0;
        for (int attempt = 0; !ok && attempt < 3; attempt++) {
            ok = i2c_write(&codec_bus, address, table[i], 2);
            if (!ok)
                time_delay_ms(2);
        }
        failed += !ok;
        if (table[i][0] == 0 && (table[i][1] & 0x80u))
            time_delay_ms(5);                   /* after a reset write */
    }
    return failed;
}

#define COUNT(t) (sizeof t / sizeof t[0])

/* returns the codec writes never acknowledged: ADC count in the low byte, DAC count above it */
static int codec_setup(void)
{
    gpio_init(GPIO3, 4, 1, 1);                  /* SCL and SDA are push-pull outputs, as in the original */
    gpio_init(GPIO3, 5, 1, 1);
    i2c_bus_clear(&codec_bus);
    int adc;
    if (i2c_write(&codec_bus, ADC_A, 0, 0))     /* the address alone, as the original probes */
        adc = codec_write(ADC_A, adc10_v111, COUNT(adc10_v111));
    else
        adc = codec_write(ADC_B, adc13_v111, COUNT(adc13_v111));
    int dac = codec_write(DAC, dac_v111, COUNT(dac_v111));
    /* audio_stop leaves the volume at the bottom and the DAC keeps it through a restart: back to 0 dB */
    static const uint8_t volume_0db[1][2] = { { 0x14, 0xbf } };
    return adc | (dac + codec_write(DAC, volume_0db, 1)) << 8;
}

/* the transmitter started with the FIFO reset last, before the DMA may fill it (see qme200/audio.c) */
static void sai_tx_start(void)
{
    R32(SAI1_TCSR) = SAI_FIFO_RESET;
    R32(SAI1_TCSR) = SAI_DMA;
    time_delay_ms(1);
    R32(SAI1_TCSR) = SAI_ENABLED | SAI_DMA;
    time_delay_ms(1);
    R32(SAI1_TCSR) = SAI_ENABLED | SAI_DMA | SAI_FLAGS;
}

int audio_start(void)
{
    int failed = codec_setup();
    dma_setup();
    for (unsigned i = 0; i < sizeof sai_v111 / sizeof sai_v111[0]; i++) {
        uint32_t reg = sai_v111[i][0], value = sai_v111[i][1];
        R32(reg) = reg == SAI1_TCSR ? value & ~(SAI_ENABLED | SAI_DMA) : value;
    }
    sai_tx_start();
    R8(NVIC_IPR + RX_CH) = 0x20;
    R32(NVIC_ISER) = 1u << RX_CH;
    time_delay_ms(200);                         /* the converters settle before anything reaches the output */
    running = 1;
    return failed;
}
