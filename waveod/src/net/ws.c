/* see ws.h */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net/ws.h"

#define HEAD_MAX   2048                 /* the client's request */
#define FRAME_MAX  1024                 /* a packet is 128 bytes at most */
#define OUT_MAX    4096
#define HANDSHAKE_MS 5000
#define RX_MAX     4096

static int listener = -1, client = -1;
static const char *only_origin;
static int shaken;                      /* the client is a WebSocket now */
static uint32_t since;                  /* the client came */
static uint8_t in[HEAD_MAX > FRAME_MAX + 14 ? HEAD_MAX : FRAME_MAX + 14];
static int in_len;
static uint8_t out[OUT_MAX];
static int out_len;
static int waiting;                     /* the frame at the head of `in` was unmasked and waits for room in rxq */
static uint8_t rxq[RX_MAX];             /* the bytes of the messages that came, until the editor's link takes them */
static int rx_head, rx_tail;            /* counts, not places: head - tail bytes wait */

/* ---- SHA-1 and base64, for the handshake only */
static uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }

static void sha1(const uint8_t *msg, size_t len, uint8_t out20[20])
{
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    uint8_t blk[128];
    size_t total = len + 9, padded = (total + 63) / 64 * 64;
    for (size_t at = 0; at < padded; at += 64) {
        for (int i = 0; i < 64; i++) {
            size_t k = at + (size_t)i;
            blk[i] = k < len ? msg[k] : k == len ? 0x80 : 0;
            if (k >= padded - 8)
                blk[i] = (uint8_t)(((uint64_t)len * 8) >> (8 * (padded - 1 - k)));
        }
        uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)blk[4 * i] << 24 | (uint32_t)blk[4 * i + 1] << 16 | (uint32_t)blk[4 * i + 2] << 8 | blk[4 * i + 3];
        for (int i = 16; i < 80; i++)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20)      f = (b & c) | (~b & d),          k = 0x5A827999;
            else if (i < 40) f = b ^ c ^ d,               k = 0x6ED9EBA1;
            else if (i < 60) f = (b & c) | (b & d) | (c & d),   k = 0x8F1BBCDC;
            else             f = b ^ c ^ d,               k = 0xCA62C1D6;
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    for (int i = 0; i < 20; i++)
        out20[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

void ws_accept_key(const char *key, char o[29])
{
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t buf[128], d[20];
    size_t n = strlen(key);
    if (n > 64)
        n = 64;
    memcpy(buf, key, n);
    memcpy(buf + n, guid, sizeof guid - 1);
    sha1(buf, n + sizeof guid - 1, d);
    int at = 0;
    for (int i = 0; i < 20; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < 20 ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < 20 ? d[i + 2] : 0u);
        o[at++] = b64[v >> 18];
        o[at++] = b64[v >> 12 & 63];
        o[at++] = i + 1 < 20 ? b64[v >> 6 & 63] : '=';
        o[at++] = i + 2 < 20 ? b64[v & 63] : '=';
    }
    o[at] = 0;
}

/* ---- frames */
int ws_frame(uint8_t *p, int n, int *opcode, uint8_t **payload, int *len)
{
    if (n < 2)
        return 0;
    if (p[0] & 0x70)
        return -1;
    int head = 2, size = p[1] & 0x7f, masked = p[1] >> 7;
    if (size == 126) {
        if (n < 4)
            return 0;
        size = p[2] << 8 | p[3];
        head = 4;
    } else if (size == 127) {
        return -1;
    }
    if (!masked || size > FRAME_MAX)        /* a client always masks */
        return -1;
    if (n < head + 4 + size)
        return 0;
    uint8_t *mask = p + head, *data = mask + 4;
    for (int i = 0; i < size; i++)
        data[i] ^= mask[i & 3];
    *opcode = p[0] & 0x0f;
    if (!(p[0] & 0x80) || *opcode == 0)     /* fragments: not part of this wire */
        return -1;
    *payload = data;
    *len = size;
    return head + 4 + size;
}

int ws_frame_head(int opcode, int len, uint8_t *o)
{
    o[0] = (uint8_t)(0x80 | opcode);
    if (len < 126) {
        o[1] = (uint8_t)len;
        return 2;
    }
    o[1] = 126;
    o[2] = (uint8_t)(len >> 8);
    o[3] = (uint8_t)len;
    return 4;
}

/* ---- the socket */
static void drop(void)
{
    if (client >= 0)
        close(client);
    client = -1;
    shaken = in_len = out_len = rx_head = rx_tail = waiting = 0;
}

static void flush(void)
{
    while (client >= 0 && out_len) {
        ssize_t w = send(client, out, (size_t)out_len, MSG_NOSIGNAL);
        if (w > 0) {
            memmove(out, out + w, (size_t)(out_len -= (int)w));
        } else {
            if (w < 0 && (errno == EAGAIN || errno == EINTR))
                return;
            drop();
        }
    }
}

static void queue(int opcode, const uint8_t *data, int n)
{
    uint8_t head[4];
    int h = ws_frame_head(opcode, n, head);
    if (client < 0 || out_len + h + n > OUT_MAX)
        return;
    memcpy(out + out_len, head, (size_t)h);
    memcpy(out + out_len + h, data, (size_t)n);
    out_len += h + n;
}

int ws_open(const char *addr, int port, const char *origin)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    if (!inet_pton(AF_INET, addr ? addr : "127.0.0.1", &a.sin_addr)) {
        fprintf(stderr, "ws: %s is not an address\n", addr);
        return -1;
    }
    listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    int on = 1;
    if (listener < 0 || setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) ||
        bind(listener, (struct sockaddr *)&a, sizeof a) || listen(listener, 2)) {
        perror("ws");
        if (listener >= 0)
            close(listener);
        listener = -1;
        return -1;
    }
    only_origin = origin;
    printf("ws: ws://%s:%d/%s\n", addr ? addr : "127.0.0.1", port, origin ? "" : " (any Origin)");
    return 0;
}

int ws_is_open(void)
{
    return listener >= 0;
}

static const char *header(const char *req, const char *name, char *value, size_t room)
{
    size_t n = strlen(name);
    for (const char *l = strstr(req, "\r\n"); l; l = strstr(l + 2, "\r\n")) {
        if (!strncasecmp(l + 2, name, n) && l[2 + n] == ':') {
            const char *v = l + 3 + n, *e = strstr(v, "\r\n");
            while (*v == ' ')
                v++;
            if (!e)
                return 0;
            size_t k = (size_t)(e - v);
            if (k >= room)
                return 0;
            memcpy(value, v, k);
            value[k] = 0;
            return value;
        }
    }
    return 0;
}

/* a page served from this computer: http(s)://localhost, 127.0.0.1 or [::1], at any port */
static int local_page(const char *origin)
{
    static const char *const hosts[] = { "localhost", "127.0.0.1", "[::1]" };
    const char *h = !strncmp(origin, "http://", 7) ? origin + 7 : !strncmp(origin, "https://", 8) ? origin + 8 : 0;
    for (int i = 0; h && i < 3; i++) {
        size_t n = strlen(hosts[i]);
        if (!strncmp(h, hosts[i], n) && (!h[n] || h[n] == ':'))
            return 1;
    }
    return 0;
}

/* whether the request's page is let in: by its Origin, which a browser always sends */
static int allowed(const char *req)
{
    char origin[256];
    const int sent = header(req, "Origin", origin, sizeof origin) != 0;
    if (!only_origin)
        return 1;
    if (!strcmp(only_origin, WS_LOCAL_PAGES))
        return sent ? local_page(origin) : !strcasestr(req, "\nOrigin:");   /* one too long to read is no local page */
    return sent && !strcmp(origin, only_origin);
}

static void refuse(const char *status)
{
    char r[128];
    int n = snprintf(r, sizeof r, "HTTP/1.1 %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n", status);
    (void)!send(client, r, (size_t)n, MSG_NOSIGNAL);
    drop();
}

/* a request waiting: 1 = became a WebSocket, 0 = not yet, drops the client otherwise */
static int handshake(void)
{
    in[in_len < (int)sizeof in ? in_len : (int)sizeof in - 1] = 0;
    char *end = strstr((char *)in, "\r\n\r\n");
    if (!end) {
        if (in_len >= HEAD_MAX - 1)
            refuse("431 Request Header Fields Too Large");
        return 0;
    }
    char key[96], origin[256], up[32];
    (void)end;                          /* the request keeps its last CRLF: a header is read up to it */
    if (strncmp((char *)in, "GET ", 4) || !header((char *)in, "Sec-WebSocket-Key", key, sizeof key) ||
        !header((char *)in, "Upgrade", up, sizeof up) || strcasecmp(up, "websocket")) {
        refuse("400 Bad Request");
        return 0;
    }
    if (!allowed((char *)in)) {
        printf("ws: refused a page from %s\n", header((char *)in, "Origin", origin, sizeof origin) ? origin : "(none)");
        refuse("403 Forbidden");
        return 0;
    }
    char accept[29], r[192];
    ws_accept_key(key, accept);
    int n = snprintf(r, sizeof r, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                  "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
    memcpy(out, r, (size_t)n);
    out_len = n;
    in_len = 0;
    shaken = 1;
    printf("ws: a page is connected\n");
    return 1;
}

/* the frames that are whole in `in`; 1 = the next one waits for room in the queue of the editor's link */
static int frames(void)
{
    static int op, len, used;               /* the frame that waited for room: already unmasked, in place */
    while (shaken && in_len) {
        uint8_t *data;
        if (waiting) {
            data = in + used - len;
        } else {
            used = ws_frame(in, in_len, &op, &data, &len);
        }
        if (used < 0) {
            drop();
            return 0;
        }
        if (!used)
            return 0;
        if (op == 2 && len > 0) {
            if (RX_MAX - (rx_head - rx_tail) < len) {
                waiting = 1;
                return 1;
            }
            waiting = 0;
            for (int i = 0; i < len; i++)
                rxq[(rx_head + i) % RX_MAX] = data[i];
            rx_head += len;
        } else if (op == 9) {
            queue(10, data, len);
        } else if (op == 8) {
            queue(8, data, len < 2 ? 0 : 2);
            flush();
            drop();
            return 0;
        }
        memmove(in, in + used, (size_t)(in_len -= used));
    }
    return 0;
}

static void read_client(void)
{
    while (client >= 0) {
        if (frames())                       /* the queue is full: the socket is left alone, the peer's window closes */
            return;
        if (client < 0 || in_len == (int)sizeof in)
            return drop();
        ssize_t r = recv(client, in + in_len, sizeof in - (size_t)in_len, 0);
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR))
            return drop();
        if (r < 0)
            return;
        in_len += (int)r;
        if (!shaken && !handshake())
            continue;
    }
}

int ws_ready(void)
{
    return client >= 0 && shaken;
}

int ws_read(uint8_t *buf, int max)
{
    int n = rx_head - rx_tail < max ? rx_head - rx_tail : max;
    for (int i = 0; i < n; i++)
        buf[i] = rxq[(rx_tail + i) % RX_MAX];
    rx_tail += n;
    return n;
}

int ws_write(const uint8_t *msg, int len)
{
    if (!ws_ready() || len <= 0 || out_len + 4 + len > OUT_MAX)
        return -1;
    queue(2, msg, len);
    return 0;
}

int ws_tx_free(void)
{
    return ws_ready() && OUT_MAX - out_len > 4 ? OUT_MAX - out_len - 4 : 0;
}

void ws_poll(uint32_t now)
{
    if (listener < 0)
        return;
    int fd = accept4(listener, 0, 0, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd >= 0) {                      /* the newest page wins: a reload leaves the old one behind */
        drop();
        client = fd;
        since = now;
        int on = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    }
    if (client >= 0) {
        read_client();
        if (client >= 0 && !shaken && now - since > HANDSHAKE_MS)
            drop();
    }
    flush();
}
