/*
 * Audio of the GP-150, through one factory effect, set up as the V1.1.1 start-up trace:
 *   - input converter (clock master) at 0x10 or 0x13, as the original probes for it, and ES8156 DAC (0x08) on the
 *     software I2C bus GPIO3[4] / GPIO3[5];
 *   - SAI1 as a clock slave, RX on three data lines (6 words a frame), TX on one (2 words a frame);
 *   - eDMA channel 10 <- RX, channel 26 -> TX, ping-pong buffers of 2 x 64 frames (IRQ 10).
 * RX words 0 and 3 are the guitar at two gains, word 3 ten times word 0. Input stage as the original's (0x1e4a0):
 * DC removed from both, then word 3 / 10.01 for small signals, crossing over to word 0 before word 3 clips.
 * The mono result goes through the effect (fx.c) to both outputs. Test bench, while the level on this board is
 * not settled: the input can be word 0 alone, the original's mix or word 3 / 10.01 alone, and the output level
 * goes from the original's with its volume knob at the top (0 dB) down in steps of 6 dB.
 */
#include "board/gp150/board.h"
#include "board/gp150/board_v111.h"
#include "board/qme200/board.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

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

__attribute__((section(".dma_buffers"), aligned(32))) static int32_t rx_buf[RX_LEN];
__attribute__((section(".dma_buffers"), aligned(32))) static int32_t tx_buf[TX_LEN];

static const struct i2c_bus codec_bus = { .scl_gpio = GPIO3, .scl = 4, .sda_gpio = GPIO3, .sda = 5, .half_us = 5 };

static volatile uint32_t blocks;
static volatile int running, muted;
static volatile float peak_in, peak_out;
static volatile uint32_t invalid;
static volatile float raw0, raw3;                   /* input peaks, int32 units */
static volatile int input_mode = INPUT_MIX;
static volatile float out_gain = 0.25f;

void audio_set_input(int mode) { input_mode = mode; }

void audio_set_output(int steps_down) { out_gain = 1.0f / (float)(1 << steps_down); }

void audio_raw_peaks(float *word0, float *word3)
{
    *word0 = raw0 / 2147483648.0f;
    *word3 = raw3 / 2147483648.0f;
    raw0 = raw3 = 0.0f;
}

/* silence faded in and out around an effect change */
void audio_mute(int on) { muted = on; }

/* largest sample into and out of the effect since the last call (effect units), blocks with a NaN so far */
uint32_t audio_levels(float *in_peak, float *out_peak)
{
    *in_peak = peak_in;
    *out_peak = peak_out;
    peak_in = peak_out = 0.0f;
    return invalid;
}

uint32_t audio_blocks(void) { return blocks; }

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
    static float dc0, dc3, env, fade = 1.0f;
    float io[OUT_W * FRAMES], aux[OUT_W * FRAMES];
    for (int i = 0; i < FRAMES; i++) {
        float x0 = (float)in[IN_W * i], x3 = (float)in[IN_W * i + 3];
        float a0 = x0 < 0.0f ? -x0 : x0, a3 = x3 < 0.0f ? -x3 : x3;
        raw0 = a0 > raw0 ? a0 : raw0;
        raw3 = a3 > raw3 ? a3 : raw3;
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
        if (input_mode != INPUT_MIX)
            k = input_mode == INPUT_WORD0 ? 1.0f : 0.0f;
        float x = (x3 / GAIN_RATIO * (1.0f - k) + x0 * k) / SCALE;
        io[2 * i] = io[2 * i + 1] = aux[2 * i] = aux[2 * i + 1] = x;
    }
    if (running) {
        float high_in = peak_in, high_out = peak_out;
        for (int i = 0; i < FRAMES; i++) {
            float v = io[2 * i] < 0.0f ? -io[2 * i] : io[2 * i];
            high_in = v > high_in ? v : high_in;
        }
        fx_process(io, aux);
        int bad = 0;
        for (int i = 0; i < OUT_W * FRAMES; i++) {
            float v = io[i];
            if (v != v) {
                bad = 1;
                v = 0.0f;
            }
            fade += ((muted ? 0.0f : 1.0f) - fade) * RAMP;
            float a = v < 0.0f ? -v : v;
            high_out = a > high_out ? a : high_out;
            v = v > CLIP ? CLIP : v < -CLIP ? -CLIP : v;
            out[i] = (int32_t)(v * fade * out_gain * SCALE);
        }
        peak_in = high_in;
        peak_out = high_out;
        invalid += (uint32_t)bad;
    }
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
