/*
 * The web editor's files over HTTP, to this computer only: what `npm run build:desktop` (wavebox-web) left in a folder.
 * GET of a file in it, and of /t3k-file, the last one downloaded from TONE3000; the editor itself talks over the WebSocket (net/ws.h). A thread of its own, so
 * sending a file never holds the program's loop.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "desktop.h"
#include "t3k.h"

static int listener = -1;
static char root[768];

static const char *type_of(const char *path)
{
    static const char *const types[][2] = {
        { ".html", "text/html; charset=utf-8" }, { ".js", "text/javascript" }, { ".css", "text/css" },
        { ".json", "application/json" }, { ".svg", "image/svg+xml" }, { ".png", "image/png" }, { ".webp", "image/webp" }, { ".woff2", "font/woff2" },
    };
    const char *dot = strrchr(path, '.');
    for (unsigned i = 0; dot && i < sizeof types / sizeof types[0]; i++)
        if (!strcmp(dot, types[i][0]))
            return types[i][1];
    return "application/octet-stream";
}

static int send_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static void answer(int fd)
{
    char req[4096], path[1280], head[256], block[16384];
    size_t got = 0;
    while (got < sizeof req - 1) {
        ssize_t r = recv(fd, req + got, sizeof req - 1 - got, 0);
        if (r <= 0)
            return;
        got += (size_t)r;
        req[got] = 0;
        if (strstr(req, "\r\n\r\n"))
            break;
    }
    char *url = !strncmp(req, "GET /", 5) ? req + 4 : 0, *end = url ? url + strcspn(url, " ?#\r\n") : 0;
    FILE *f = 0;
    struct stat st;
    if (url) {
        *end = 0;
        if (!strcmp(url, "/t3k-file")) {    /* the program's choice of file, never the page's */
            snprintf(path, sizeof path, "%s", t3k_fetched());
            if (!stat(path, &st) && S_ISREG(st.st_mode))
                f = fopen(path, "rb");
        } else if (!strstr(url, "..")) {    /* the built files have plain names: nothing is decoded */
            snprintf(path, sizeof path, "%s%s%s", root, url, end[-1] == '/' ? "index.html" : "");
            if (!stat(path, &st) && S_ISREG(st.st_mode))
                f = fopen(path, "rb");
        }
    }
    if (!f) {
        static const char none[] = "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
        send_all(fd, none, sizeof none - 1);
        return;
    }
    int n = snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: %s\r\n"
                     "Content-Length: %lld\r\nCache-Control: no-cache\r\n\r\n", type_of(path), (long long)st.st_size);
    size_t k;
    if (!send_all(fd, head, (size_t)n))
        while ((k = fread(block, 1, sizeof block, f)) > 0 && !send_all(fd, block, k)) {}
    fclose(f);
}

static void *serve(void *unused)
{
    const struct timeval wait = { 3, 0 };       /* a browser's idle connection does not stop the others for long */
    for (;;) {
        int fd = accept4(listener, 0, 0, SOCK_CLOEXEC);
        if (fd < 0) {
            usleep(100000);
            continue;
        }
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
        answer(fd);
        close(fd);
    }
    return 0;
}

int desktop_web_start(const char *dir, int port)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port),
                             .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    pthread_t t;
    int on = 1;
    snprintf(root, sizeof root, "%s", dir);
    listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) ||
        bind(listener, (struct sockaddr *)&a, sizeof a) || listen(listener, 8) || pthread_create(&t, 0, serve, 0)) {
        perror("web editor");
        if (listener >= 0)
            close(listener);
        listener = -1;
        return -1;
    }
    pthread_detach(t);
    return 0;
}
