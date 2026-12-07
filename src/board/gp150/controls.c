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
#define DEAD_BAND   16                  /* of 4095, as the original */
#define DETENT      4
#define SETTLE      10                  /* polls a part of a detent waits before it counts or is dropped */

static uint32_t filtered, shown;
static uint16_t counted[ENCODERS];
static int16_t part[ENCODERS];
static uint8_t waited[ENCODERS];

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
    R32(ADC1_HC0) = VOL_CHANNEL;        /* the next one, taken by controls_volume */

    for (unsigned i = 0; i < sizeof xbar_v111 / sizeof xbar_v111[0]; i++)
        R16(xbar_v111[i][0]) = (uint16_t)xbar_v111[i][1];
    for (unsigned i = 0; i < sizeof enc_v111 / sizeof enc_v111[0]; i++)
        R16(enc_v111[i][0]) = (uint16_t)enc_v111[i][1];
    for (int e = 0; e < ENCODERS; e++)
        counted[e] = enc_count(e);
}

/* once per poll; 0..255 */
uint32_t controls_volume(void)
{
    if (R32(ADC1_HS) & 1u) {
        filtered = (3 * filtered + adc_take()) / 4;
        R32(ADC1_HC0) = VOL_CHANNEL;
        uint32_t moved = filtered > shown ? filtered - shown : shown - filtered;
        int at_an_end = filtered >> 4 == 0 || filtered >> 4 == 255;
        if (moved >= DEAD_BAND || at_an_end)
            shown = filtered;
    }
    return shown >> 4;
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
