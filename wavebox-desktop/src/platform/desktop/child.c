/* See child.h. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "child.h"

int child_running(const struct child *c) { return c->pid > 0; }

static void end(struct child *c)
{
    if (c->pid > 0) {
        close(c->to);
        close(c->from);
        kill(c->pid, SIGKILL);
        waitpid(c->pid, 0, 0);
    }
    c->pid = 0;
    c->have = 0;
}

void child_stop(struct child *c)
{
    end(c);
    c->len = 0;
    if (c->state)
        c->state[0] = 0;
}

/* t3k/`name` beside the program */
static const char *script_path(const char *name)
{
    static char path[1024];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 64);
    char *slash = n > 0 ? (path[n] = 0, strrchr(path, '/')) : 0;
    if (!slash)
        return 0;
    snprintf(slash, 64, "/t3k/%s", name);
    return access(path, R_OK) ? 0 : path;
}

const char *child_start(struct child *c, const char *script, const char *a, const char *b)
{
    const char *path = script_path(script);
    int in[2], out[2];
    child_stop(c);
    if (!path)
        return "its helper is not beside the program";
    if (!c->state && !((c->state = calloc(1, CHILD_MAX)) && (c->reading = malloc(CHILD_MAX))))
        return "out of memory";
    if (pipe2(in, O_CLOEXEC))
        return "it could not be started";
    if (pipe2(out, O_CLOEXEC)) {
        close(in[0]), close(in[1]);
        return "it could not be started";
    }
    signal(SIGPIPE, SIG_IGN);
    pid_t pid = fork();
    if (!pid) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        for (int fd = 3; fd < 1024; fd++)       /* the card and the ports stay the program's */
            close(fd);
        execlp("python3", "python3", "-B", path, a, b, (char *)0);
        _exit(127);
    }
    close(in[0]), close(out[1]);
    if (pid < 0) {
        close(in[1]), close(out[0]);
        return "it could not be started";
    }
    c->pid = pid, c->to = in[1], c->from = out[0];
    fcntl(c->from, F_SETFL, O_NONBLOCK);
    return 0;
}

int child_send(struct child *c, const char *line)
{
    size_t n = strlen(line);
    if (c->pid <= 0 || write(c->to, line, n) != (ssize_t)n || write(c->to, "\n", 1) != 1)
        return -1;
    c->state[c->len = 0] = 0;
    return 0;
}

int child_poll(struct child *c)
{
    if (c->pid <= 0)
        return 0;
    ssize_t n = read(c->from, c->reading + c->have, CHILD_MAX - 1 - c->have);
    if (n == 0) {                               /* it ended by itself: no python3, or an error of its own */
        end(c);
        c->len = (uint32_t)snprintf(c->state, CHILD_MAX, "{\"state\":\"error\",\"error\":\"helper_ended\"}");
        return 1;
    }
    if (n < 0)
        return 0;
    c->have += (uint32_t)n;
    int got = 0;
    char *nl;
    while ((nl = memchr(c->reading, '\n', c->have))) {
        uint32_t line = (uint32_t)(nl - c->reading);
        memcpy(c->state, c->reading, line);
        c->state[c->len = line] = 0;
        got = 1;
        c->have -= line + 1;
        memmove(c->reading, nl + 1, c->have);
    }
    if (c->have == CHILD_MAX - 1)
        c->have = 0;
    return got;
}
