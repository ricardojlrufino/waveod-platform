/*
 * VOL knob and the four encoders of the GP-150, as the V1.1.1 app reads them:
 *   - VOL: potentiometer on ADC1 channel 12 (its analog channel 0, handler 0x29e8c: value / 255);
 *   - encoders: quadrature decoders ENC1-4 wired through XBARA1 (board_v111.h), 4 counts per detent (0xd94c).
 * Which knob on the panel is E1..E4 and which way each counts is as found on the pedal.
 */
#include "board/gp150/board.h"
#include "board/gp150/board_v111.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

#define ADC1_HC0   (ADC1 + 0x00)
#define ADC1_HS    (ADC1 + 0x20)
#define ADC1_R0    (ADC1 + 0x24)
#define ADC1_CFG   (ADC1 + 0x44)
#define ADC1_GC    (ADC1 + 0x48)
#define ADC1_GS    (ADC1 + 0x4c)
#define VOL_CHANNEL 12
#define EXP_CHANNEL 8                   /* the EXP / FS jack's tip as an analog input (GPIO_AD_B1_03) */
#define BAT_CHANNEL 14                  /* the battery through a divider of about 1.96 */
#define BAT_EVERY   64                  /* conversions of the others for one of it */
#define EXP_SPAN    2048                /* the least travel taken for a whole pedal, of 4095 */
#define DEAD_BAND   16                  /* of 4095, as the original */
#define DETENT      4
#define SETTLE      10                  /* polls a part of a detent waits before it counts or is dropped */

static uint32_t filtered, shown;
static uint16_t counted[ENCODERS];
static int16_t part[ENCODERS];
static uint8_t waited[ENCODERS];
static int converting, pedal_on;        /* the channel under conversion */
static uint32_t pedal, pedal_lo, pedal_hi;
static uint32_t battery;                /* filtered, x16 */
static unsigned conversions;

static uint16_t enc_count(int e)
{
    (void)R16(ENC(e) + 0x0e);           /* UPOS: reading it latches the position */
    return R16(ENC(e) + 0x10);
}

static uint32_t adc_take(void)
{
    for (uint32_t t = 0; !(R32(ADC1_HS) & 1u) && t < 1000; t++)
        time_delay_us(1);
    return R32(ADC1_R0) & 0xfffu;
}

void controls_init(void)
{
    R32(ADC1_CFG) = 0xc338u;            /* 12 bit, long sample, 32-sample average, software trigger */
    R32(ADC1_GC) = 0x21u;
    R32(ADC1_GS) = 2u;
    R32(ADC1_GC) = 0xa1u;               /* calibrate */
    for (uint32_t t = 0; (R32(ADC1_GC) & 0x80u) && t < 1000; t++)
        time_delay_us(10);
    R32(ADC1_HC0) = VOL_CHANNEL;
    filtered = shown = adc_take();
    converting = VOL_CHANNEL;
    R32(ADC1_HC0) = VOL_CHANNEL;        /* the next one, taken by controls_volume */

    for (unsigned i = 0; i < sizeof xbar_v111 / sizeof xbar_v111[0]; i++)
        R16(xbar_v111[i][0]) = (uint16_t)xbar_v111[i][1];
    for (unsigned i = 0; i < sizeof enc_v111 / sizeof enc_v111[0]; i++)
        R16(enc_v111[i][0]) = (uint16_t)enc_v111[i][1];
    for (int e = 0; e < ENCODERS; e++)
        counted[e] = enc_count(e);
}

/* the conversion done, if one is, and the next started: VOL, and the pedal in turns with it */
static void adc_step(void)
{
    if (!(R32(ADC1_HS) & 1u))
        return;
    uint32_t v = adc_take();
    if (converting == VOL_CHANNEL) {
        filtered = (3 * filtered + v) / 4;
    } else if (converting == BAT_CHANNEL) {
        battery = battery ? battery - battery / 16 + v : 16 * v;
    } else {
        pedal = pedal == ~0u ? v : (3 * pedal + v) / 4;
        pedal_lo = pedal < pedal_lo ? pedal : pedal_lo;
        pedal_hi = pedal > pedal_hi ? pedal : pedal_hi;
    }
    converting = converting != VOL_CHANNEL ? VOL_CHANNEL :
                 ++conversions % BAT_EVERY == 1 ? BAT_CHANNEL : pedal_on ? EXP_CHANNEL : VOL_CHANNEL;
    R32(ADC1_HC0) = (uint32_t)converting;
}

/* once per poll; 0..255 */
uint32_t controls_volume(void)
{
    adc_step();
    uint32_t moved = filtered > shown ? filtered - shown : shown - filtered;
    int at_an_end = filtered >> 4 == 0 || filtered >> 4 == 255;
    if (moved >= DEAD_BAND || at_an_end)
        shown = filtered;
    return shown >> 4;
}

void controls_pedal_enable(int on)
{
    pedal_on = on;
    pedal = ~0u;
    pedal_lo = 4095;
    pedal_hi = 0;
}

/* The pedal, 0 (heel) .. 127 (toe), or -1: none yet. Its ends are learnt: the travel seen is the whole of it once it
   is at least EXP_SPAN, so one sweep from end to end calibrates it. */
int controls_pedal(void)
{
    if (!pedal_on || pedal == ~0u)
        return -1;
    uint32_t lo = pedal_lo, hi = pedal_hi;
    if (hi - lo < EXP_SPAN) {
        lo = hi > EXP_SPAN ? (lo < hi - EXP_SPAN ? lo : hi - EXP_SPAN) : 0;
        hi = lo + EXP_SPAN;
    }
    uint32_t margin = (hi - lo) / 50;       /* so that both ends are reached */
    lo += margin;
    hi -= margin;
    return pedal <= lo ? 0 : pedal >= hi ? 127 : (int)((pedal - lo) * 127 / (hi - lo));
}

/* the battery's voltage, 0 = nothing believable read. Only read: the power controller is not spoken to. */
int controls_battery_mv(void)
{
    int mv = (int)(battery / 16u * 6468u / 4095u);         /* 3.3 V full scale x 1.96 */
    return mv >= 2500 && mv <= 4500 ? mv : 0;
}

/* detents of encoder e since the last call; call once per poll */
int controls_turned(int e)
{
    uint16_t now = enc_count(e);
    int moved = part[e] + (int16_t)(now - counted[e]);
    counted[e] = now;
    int steps = moved / DETENT;
    part[e] = (int16_t)(moved - steps * DETENT);
    if (steps || !part[e]) {
        waited[e] = 0;
    } else if (++waited[e] >= SETTLE) {
        steps = part[e] >= DETENT / 2 ? 1 : part[e] <= -DETENT / 2 ? -1 : 0;
        part[e] = 0;
        waited[e] = 0;
    }
    return steps;
}
