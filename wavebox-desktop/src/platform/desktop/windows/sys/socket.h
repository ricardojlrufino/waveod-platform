/* Winsock as net/ws.c and web.c use the sockets of POSIX: the same calls, errors in errno. They close only sockets. */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <errno.h>
#include <sys/time.h>
#include <unistd.h>

#define SOCK_NONBLOCK 0x10000
#define SOCK_CLOEXEC  0x20000
#define MSG_NOSIGNAL  0

static inline int sock_result(int r)
{
    if (r == SOCKET_ERROR) {
        const int e = WSAGetLastError();
        errno = e == WSAEWOULDBLOCK || e == WSAETIMEDOUT ? EAGAIN : e == WSAEINTR ? EINTR : e == WSAEADDRINUSE ? EADDRINUSE
              : e == WSAEACCES ? EACCES : EIO;
    }
    return r;
}

static inline int sock_ready(SOCKET s, int flags)
{
    u_long on = 1;
    if (s == INVALID_SOCKET)
        return sock_result(SOCKET_ERROR);
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    if (flags & SOCK_NONBLOCK)
        ioctlsocket(s, FIONBIO, &on);
    return (int)s;
}

static inline int sock_new(int family, int type, int protocol)
{
    return sock_ready(socket(family, type & 0xffff, protocol), type);
}

static inline int accept4(int s, struct sockaddr *a, int *n, int flags)
{
    return sock_ready(accept((SOCKET)s, a, n), flags);
}

/* SO_REUSEADDR lets a second program take the port here: the opposite is asked for. The waits are in ms, not a timeval */
static inline int sock_option(int s, int level, int name, const void *v, int n)
{
    if (level == SOL_SOCKET && name == SO_REUSEADDR)
        name = SO_EXCLUSIVEADDRUSE;
    if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO)) {
        const struct timeval *t = v;
        const DWORD ms = (DWORD)(t->tv_sec * 1000 + t->tv_usec / 1000);
        return sock_result(setsockopt((SOCKET)s, level, name, (const char *)&ms, sizeof ms));
    }
    return sock_result(setsockopt((SOCKET)s, level, name, v, n));
}

static inline int sock_bind(int s, const struct sockaddr *a, int n) { return sock_result(bind((SOCKET)s, a, n)); }
static inline ssize_t sock_send(int s, const void *p, size_t n, int f) { return sock_result(send((SOCKET)s, p, (int)n, f)); }
static inline ssize_t sock_recv(int s, void *p, size_t n, int f) { return sock_result(recv((SOCKET)s, p, (int)n, f)); }
static inline int sock_close(int s) { return closesocket((SOCKET)s); }

#define socket(f, t, p)             sock_new(f, t, p)
#define setsockopt(s, l, o, v, n)   sock_option(s, l, o, v, n)
#define bind(s, a, n)               sock_bind(s, a, n)
#define send(s, p, n, f)            sock_send(s, p, n, f)
#define recv(s, p, n, f)            sock_recv(s, p, n, f)
#define close(s)                    sock_close(s)
