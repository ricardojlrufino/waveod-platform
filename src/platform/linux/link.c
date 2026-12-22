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
/* the editor's SysEx stream (editor/link.c) over the same line: frames of EDITOR_FRAME and up to LINK_PACKET - 1 bytes of it */
#define EDITOR_FRAME 0xF1
#define EDITOR_RX    2048
static uint8_t ed_rx[EDITOR_RX];
static int ed_head, ed_tail;

/* the box's own use, for the panel: every core since the last call, and the RAM that is not available, % */
static unsigned sys_cpu(void)
{
    static unsigned long long last_total, last_idle;
    unsigned long long t[8] = { 0 }, total = 0;
    unsigned used = 0;
    FILE *f = fopen("/proc/stat", "r");
    if (!f)
        return 0;
    if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6],
               &t[7]) >= 4) {
        for (int i = 0; i < 8; i++)
            total += t[i];
        unsigned long long idle = t[3] + t[4], d = total - last_total;      /* idle and iowait */
        if (last_total && d && idle - last_idle <= d)
            used = (unsigned)(100 * (d - (idle - last_idle)) / d);
        last_total = total;
        last_idle = idle;
    }
    fclose(f);
    return used;
}

static unsigned sys_mem(void)
{
    unsigned long long total = 0, available = 0, v;
    char line[128];
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "MemTotal: %llu", &v) == 1)
            total = v;
        else if (sscanf(line, "MemAvailable: %llu", &v) == 1)
            available = v;
    }
    fclose(f);
    return total && available <= total ? (unsigned)(100 * (total - available) / total) : 0;
}

static speed_t baud_of(int baud)
{
    return baud == 115200 ? B115200 : baud == 460800 ? B460800 : B921600;
}

/* the port as given, or, for /dev/ttyUSBn, the first ttyUSB there is: a USB serial that was unplugged and put back
   comes up under another number while the old one is still held */
static void reopen(void)
{
    static char found[32];
    fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0 && !strncmp(path, "/dev/ttyUSB", 11))
        for (int n = 0; n < 10 && fd < 0; n++) {
            snprintf(found, sizeof found, "/dev/ttyUSB%d", n);
            fd = open(found, O_RDWR | O_NOCTTY | O_NONBLOCK);
            if (fd >= 0)
                path = found;
        }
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

void panel_open(const char *tty, int baud)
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
    if (n > 1 && frame[0] == EDITOR_FRAME) {    /* the editor's: a piece of the byte stream */
        for (int i = 1; i < n; i++)
            if (ed_head - ed_tail < EDITOR_RX)
                ed_rx[ed_head++ % EDITOR_RX] = frame[i];
        return;
    }
    if (n == 1 || in_count == QUEUE)            /* a ping */
        return;
    int at = (in_from + in_count++) % QUEUE;
    memcpy(in[at], frame, (size_t)n);
    in_len[at] = n;
}

/* a line for the panel's log tab: "!log <text>" (the panel shows it; the box's own lines come here too) */
void panel_log(const char *tex)
{
    char out[256];
    int n = snprintf(out, sizeof out, "!log %.200s\n", tex);
    if (n > 0)
        send(out, n < (int)sizeof out ? n : (int)sizeof out - 1);
}

/* the last lines of the kernel log for the panel's "#dmesg", then "!log end" */
static void dump_dmesg(void)
{
    FILE *p = popen("dmesg 2>/dev/null | tail -n 80", "r");
    if (p) {
        char l[256];
        while (fgets(l, sizeof l, p)) {
            l[strcspn(l, "\r\n")] = 0;
            panel_log(l);
        }
        pclose(p);
    }
    panel_log("end");
}

/* what is between frames: the panel's log, a line at a time */
static void text(uint8_t c)
{
    static char line[256];
    static unsigned n;
    if (c == '\n' || n == sizeof line - 1) {
        line[n] = 0;
        char reply[1536];
        int len = 0;
        if (n && !strcmp(line, "#dmesg"))
            dump_dmesg();
        else if (n && line[0] == '#')
            len = settings_line(line, reply, sizeof reply);
        if (len)
            send(reply, len);
        else if (n && line[0] != '@' && line[0] != '#')     /* "@": requests for usbsr's web server */
            printf("panel: %s\n", line);
        n = 0;
    } else if (c >= ' ') {
        line[n++] = (char)c;
    }
}

void panel_poll(uint32_t now_ms)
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
            if (n == 0 || (errno != EAGAIN && errno != EINTR)) {    /* unplugged: a hung-up port reads 0 */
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
            send(line, snprintf(line, sizeof line, "!audio %d %d\n", audio_plugging(), audio_card_up()));
#ifdef WAVEOD_A64                /* the two rows run on two cores: the panel counts its DSP by row */
            send(line, snprintf(line, sizeof line, "!lanes 2\n"));
#endif
            send(line, snprintf(line, sizeof line, "!sys %u %u\n", sys_cpu(), sys_mem()));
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

/* the editor's port (usb_midi_* of platform/linux/midi_ws.c): the panel's line, while the panel is up */
int panel_editor_ready(void) { return fd >= 0 && up; }

int panel_editor_read(uint8_t *buf, int max)
{
    int n = ed_head - ed_tail < max ? ed_head - ed_tail : max;
    for (int i = 0; i < n; i++)
        buf[i] = ed_rx[(ed_tail + i) % EDITOR_RX];
    ed_tail += n;
    if (ed_tail == ed_head)
        ed_head = ed_tail = 0;
    return n;
}

int panel_editor_free(void)
{
    int queued = 0;
    if (fd < 0 || !up)
        return 0;
    ioctl(fd, TIOCOUTQ, &queued);
    return queued < 4096 ? 4096 - queued : 0;
}

int panel_editor_write(const uint8_t *msg, int len)
{
    if (fd < 0 || !up || len <= 0 || panel_editor_free() < len + len / 100 * 4 + 16)
        return -1;
    for (int at = 0; at < len;) {
        uint8_t piece[LINK_PACKET];
        int n = len - at < LINK_PACKET - 1 ? len - at : LINK_PACKET - 1;
        piece[0] = EDITOR_FRAME;
        memcpy(piece + 1, msg + at, (size_t)n);
        put(piece, n + 1);
        at += n;
    }
    return 0;
}
