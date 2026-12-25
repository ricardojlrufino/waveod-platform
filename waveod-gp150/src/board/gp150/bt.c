/*
 * The Bluetooth SoC on LPSPI1 (GPIO_SD_B0_00..03), the processor as the slave, as the V1.1.1 app: 172 bytes a
 * transfer (u16 length, then the frame), one way at a time, by eDMA. GPIO2[9] high = a transfer is ready for the
 * module's clock; GPIO1[10] low = the module has something to say; GPIO2[8] = we are listening.
 * The BT LED is GPIO2[15], as the original's: blinking (500 ms) while on and waiting, lit while connected.
 */
#include "board/gp150/board.h"
#include "board/gp150/bt_link.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "platform/time.h"

#define LPSPI1      0x40394000u
#define SPI_CR      (LPSPI1 + 0x10)
#define SPI_SR      (LPSPI1 + 0x14)
#define SPI_DER     (LPSPI1 + 0x1c)
#define SPI_CFGR1   (LPSPI1 + 0x24)
#define SPI_FCR     (LPSPI1 + 0x58)
#define SPI_TCR     (LPSPI1 + 0x60)
#define SPI_TDR     (LPSPI1 + 0x64)
#define SPI_RDR     (LPSPI1 + 0x74)
#define CR_MEN      (1u << 0)
#define CR_RST      (1u << 1)
#define CR_RTF      (1u << 8)
#define CR_RRF      (1u << 9)
#define TCR_SLAVE   0xc0000007u                 /* CPOL 1, CPHA 1, 8 bits, the most significant first */

#define RX_CH       4                           /* eDMA channels, below the audio's */
#define TX_CH       5
#define RX_REQUEST  13u                         /* DMAMUX sources: LPSPI1 */
#define TX_REQUEST  14u
#define DMA0_CERQ   0x400e801au
#define DMA0_CDNE   0x400e801cu

#define PIN_LISTEN  8                           /* GPIO2 */
#define PIN_ARMED   9                           /* GPIO2 */
#define PIN_TALK    10                          /* GPIO1, from the module */
#define PIN_LED     15                          /* GPIO2, high = lit; an output from the start (pins.c) */
#define BLINK_MS    500

#define BLOCK       (2 + BT_FRAME_MAX)
#define GIVE_UP_MS  200                         /* armed and never clocked */

enum { IDLE, SENDING, RECEIVING };

static __attribute__((section(".dma_buffers"), aligned(32))) uint8_t in_block[BLOCK], out_block[BLOCK];
static struct bt_link link;
static volatile int phase, done;
static uint32_t armed_at;
static uint8_t next[BT_FRAME_MAX];
static int next_len;                            /* a frame still to go: it waits while the module talks */

/* what happened, read over MIDI (utils/peek.py) */
struct bt_count {
    uint32_t sends, receives, done, gave_up;
    uint32_t left;                              /* bytes not clocked in the last transfer given up */
    uint32_t talk;                              /* polls that found the module asking to speak */
    uint32_t polls;
} bt_count;

/* the last frames from the module: count, then 8 slots of length and the first 47 bytes */
#define LOG_SLOTS 8
struct bt_log {
    uint32_t n;
    uint8_t frame[LOG_SLOTS][48];
} bt_log;

static void channel(int ch, uint32_t from, int from_step, uint32_t to, int to_step)
{
    uint32_t t = DMA_TCD(ch);
    R8(DMA0_CDNE) = (uint8_t)ch;
    R16(t + 0x1c) = 0;
    R32(t + 0x00) = from;
    R16(t + 0x04) = (uint16_t)from_step;
    R16(t + 0x06) = 0;                          /* bytes */
    R32(t + 0x08) = 1;
    R32(t + 0x0c) = 0;
    R32(t + 0x10) = to;
    R16(t + 0x14) = (uint16_t)to_step;
    R16(t + 0x16) = BLOCK;
    R32(t + 0x18) = 0;
    R16(t + 0x1e) = BLOCK;
}

/* the SPI from the start and both channels set: what is in the FIFOs or half moved is dropped */
static void spi_arm(void)
{
    R8(DMA0_CERQ) = RX_CH;
    R8(DMA0_CERQ) = TX_CH;
    R32(SPI_DER) = 0;
    R32(SPI_CR) = CR_RST;
    R32(SPI_CR) = 0;
    R32(SPI_CFGR1) = 0;                         /* slave */
    R32(SPI_FCR) = 0;                           /* a request for each byte */
    R32(SPI_CR) = CR_MEN;
    R32(SPI_CR) = CR_MEN | CR_RTF | CR_RRF;
    R32(SPI_TCR) = TCR_SLAVE;

    channel(RX_CH, SPI_RDR, 0, (uint32_t)(uintptr_t)in_block, 1);
    R16(DMA_TCD(RX_CH) + 0x1c) = 1u << 1 | 1u << 3;    /* interrupt at the end, requests off */
    channel(TX_CH, (uint32_t)(uintptr_t)out_block, 1, SPI_TDR, 0);
    R16(DMA_TCD(TX_CH) + 0x1c) = 1u << 3;
    R8(DMA0_SERQ) = RX_CH;
    R8(DMA0_SERQ) = TX_CH;
    R32(SPI_DER) = 3;
}

void bt_dma_irq(void)
{
    R8(DMA0_CINT) = RX_CH;
    gpio_write(GPIO2, PIN_ARMED, 0);
    if (phase == RECEIVING)
        gpio_write(GPIO2, PIN_LISTEN, 0);
    done = 1;
    __asm volatile("dsb" ::: "memory");
}

void bt_init(void)
{
    bt_link_init(&link);
    phase = IDLE;
    next_len = done = 0;
    R32(CCM_CCGR(1)) |= 3u;                     /* LPSPI1; its root clock is set with the display's */
    R32(DMAMUX(RX_CH)) = 0;
    R32(DMAMUX(RX_CH)) = 0x80000000u | RX_REQUEST;
    R32(DMAMUX(TX_CH)) = 0;
    R32(DMAMUX(TX_CH)) = 0x80000000u | TX_REQUEST;
    gpio_write(GPIO2, PIN_ARMED, 0);
    gpio_write(GPIO2, PIN_LISTEN, 0);
    R32(GPIO2 + 4) |= 1u << PIN_ARMED | 1u << PIN_LISTEN;
    R32(GPIO1 + 4) &= ~(1u << PIN_TALK);
    R8(NVIC_IPR + RX_CH) = 0x40;                /* below the audio (0x20) */
    R32(NVIC_ISER) = 1u << RX_CH;
}

void bt_want(int on)
{
    bt_link_want(&link, on);
}

enum bt_state bt_state(void)
{
    return bt_link_state(&link);
}

int bt_cc(int *cc, int *value)
{
    return bt_link_cc(&link, cc, value);
}

/* from the main loop: takes what arrived and arms the next transfer */
void bt_poll(void)
{
    uint32_t now = time_ms();
    bt_count.polls++;
    enum bt_state s = bt_link_state(&link);
    gpio_write(GPIO2, PIN_LED, s == BT_LINKED || (s == BT_ON && !(now / BLINK_MS & 1u)));
    if (phase != IDLE) {
        if (done) {
            bt_count.done++;
            int n = in_block[0] | in_block[1] << 8;
            if (phase == RECEIVING && n && n <= BT_FRAME_MAX) {
                uint8_t *at = bt_log.frame[bt_log.n++ % LOG_SLOTS];
                at[0] = (uint8_t)n;
                for (int i = 0; i < 47; i++)
                    at[1 + i] = in_block[2 + i];
            }
            if (phase == RECEIVING && n <= BT_FRAME_MAX)
                bt_link_rx(&link, in_block + 2, n);
        } else if (now - armed_at < GIVE_UP_MS) {
            return;
        } else {                                /* never clocked; a frame lost here is asked again by the link */
            bt_count.gave_up++;
            bt_count.left = R16(DMA_TCD(RX_CH) + 0x16);
            gpio_write(GPIO2, PIN_ARMED, 0);
            R8(DMA0_CERQ) = RX_CH;
            R8(DMA0_CERQ) = TX_CH;
            R32(SPI_DER) = 0;
        }
        phase = IDLE;
    }
    bt_suite_poll(&link);
    gpio_write(GPIO2, PIN_LISTEN, 1);
    int talk = !(R32(GPIO1 + 8) >> PIN_TALK & 1u);
    bt_count.talk += (uint32_t)talk;
    if (!next_len)
        next_len = bt_link_tx(&link, next, now);
    if (!talk && !next_len)
        return;
    int n = talk ? 0 : next_len;                /* nothing of ours goes out while it talks */
    out_block[0] = (uint8_t)n;
    out_block[1] = 0;
    for (int i = 0; i < BT_FRAME_MAX; i++)
        out_block[2 + i] = i < n ? next[i] : 0;
    if (!talk)
        next_len = 0;
    phase = talk ? RECEIVING : SENDING;
    if (talk)
        bt_count.receives++;
    else
        bt_count.sends++;
    done = 0;
    __asm volatile("dsb" ::: "memory");
    spi_arm();
    armed_at = now;
    gpio_write(GPIO2, PIN_ARMED, 1);
}
