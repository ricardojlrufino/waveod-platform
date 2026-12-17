/* board/gp150/bt_link.h's editor channel over a serial port (cobs.h). Main thread only. */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "board/gp150/bt_link.h"
#include "cobs.h"
#include "linux.h"

#define QUEUE 64

static int fd = -1;
static const char *path;
static int speed;
static uint8_t in[QUEUE][LINK_PACKET], last[LINK_PACKET];
static int in_len[QUEUE], in_from, in_count;
static uint8_t frame[LINK_FRAME];
static int got, in_frame;
static uint32_t now, heard, pinged, tried;
static int up;

static speed_t baud_of(int baud)
{
    return baud == 115200 ? B115200 : baud == 460800 ? B460800 : B921600;
}

static void reopen(void)
{
    fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
        return;
    struct termios t;
    if (!tcgetattr(fd, &t)) {
        cfmakeraw(&t);
        t.c_cflag &= ~(tcflag_t)HUPCL;          /* closing must not reset the ESP32 */
        t.c_cflag |= CLOCAL | CREAD;
        cfsetispeed(&t, baud_of(speed));
        cfsetospeed(&t, baud_of(speed));
        tcsetattr(fd, TCSANOW, &t);
        /* the ESP32 board's reset and boot pins hang on DTR and RTS: both released */
        int lines = TIOCM_DTR | TIOCM_RTS;
        ioctl(fd, TIOCMBIC, &lines);
        tcflush(fd, TCIOFLUSH);
    }
    printf("panel: %s at %d\n", path, speed);
}

void link_open(const char *tty, int baud)
{
    path = tty;
    speed = baud;
    reopen();
    if (fd < 0)
        perror(tty);
}

static void send(const void *bytes, int len)
{
    const uint8_t *out = bytes;
    for (int at = 0; fd >= 0 && at < len;) {
        ssize_t w = write(fd, out + at, (size_t)(len - at));
        if (w > 0)
            at += (int)w;
        else if (errno == EAGAIN)
            usleep(200);
        else
            break;
    }
}

static void put(const uint8_t *p, int n)
{
    uint8_t out[LINK_FRAME];
    send(out, link_encode(p, n, out));
}

static void take(void)
{
    int n = link_decode(frame, got);
    if (n <= 0 || n > LINK_PACKET)
        return;
    heard = now;
    up = 1;
    if (n == 1 || in_count == QUEUE)            /* a ping */
        return;
    int at = (in_from + in_count++) % QUEUE;
    memcpy(in[at], frame, (size_t)n);
    in_len[at] = n;
}

/* what is between frames: the panel's log, a line at a time */
static void text(uint8_t c)
{
    static char line[256];
    static unsigned n;
    if (c == '\n' || n == sizeof line - 1) {
        line[n] = 0;
        if (n && line[0] != '@')                /* "@": requests for usbsr's web server */
            printf("panel: %s\n", line);
        n = 0;
    } else if (c >= ' ') {
        line[n++] = (char)c;
    }
}

void link_poll(uint32_t now_ms)
{
    now = now_ms;
    if (fd < 0) {
        if (path && now - tried >= 1000) {
            tried = now;
            reopen();
        }
        return;
    }
    uint8_t read_[512];
    for (;;) {
        ssize_t n = read(fd, read_, sizeof read_);
        if (n <= 0) {
            if (n < 0 && errno != EAGAIN && errno != EINTR) {       /* unplugged */
                close(fd);
                fd = -1;
                up = 0;
            }
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            uint8_t b = read_[i];
            if (!b) {                           /* the end of a frame, or the start of one */
                if (in_frame && got) {
                    take();
                    in_frame = 0;
                } else {
                    in_frame = 1;
                }
                got = 0;
            } else if (in_frame) {
                if (got == (int)sizeof frame)
                    in_frame = got = 0;
                else
                    frame[got++] = b;
            } else {
                text(b);
            }
        }
    }
    if (up && now - heard > LINK_LOST_MS)
        up = 0;
    if (now - pinged >= LINK_PING_MS) {
        static const uint8_t ping = LINK_PING;
        pinged = now;
        put(&ping, 1);
        if (up) {                               /* not the editor's protocol: a line of text the panel reads */
            char line[32];
            send(line, snprintf(line, sizeof line, "!xruns %u\n", (unsigned)audio_xruns()));
            send(line, snprintf(line, sizeof line, "!cpu %u\n", (unsigned)audio_cpu()));
        }
    }
}

int bt_link_ble_up(const struct bt_link *b)
{
    (void)b;
    return up;
}

int bt_link_packet(struct bt_link *b, const uint8_t **packet)
{
    (void)b;
    if (!in_count)
        return 0;
    int n = in_len[in_from];
    memcpy(last, in[in_from], (size_t)n);
    in_from = (in_from + 1) % QUEUE;
    in_count--;
    *packet = last;
    return n;
}

/* no more than a few packets waiting in the port: what changes meanwhile is told as it is then */
int bt_link_can_say(const struct bt_link *b)
{
    (void)b;
    int queued = 0;
    if (fd < 0 || !up)
        return 0;
    ioctl(fd, TIOCOUTQ, &queued);
    return queued < 512;
}

void bt_link_say(struct bt_link *b, const uint8_t *packet, int n)
{
    (void)b;
    if (n > 0 && n <= LINK_PACKET)
        put(packet, n);
}
