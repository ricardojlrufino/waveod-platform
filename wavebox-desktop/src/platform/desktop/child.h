/* A helper script of the program's (t3k/ beside it) run by python3: commands go to its stdin as lines, and each line it
   writes is its state (JSON), the last one kept. */
#pragma once

#include <stdint.h>
#include <string.h>
#include <sys/types.h>

struct child {
    pid_t pid;
    int to, from;                       /* 0 = none; on Windows all three are handles */
    uint32_t len, have;
    char *state, *reading;              /* CHILD_MAX each, made at the first start */
};

#define CHILD_MAX   (512u << 10)

/* t3k/`script` with up to two arguments; 0 = started, else why not */
const char *child_start(struct child *c, const char *script, const char *a, const char *b);
int child_running(const struct child *c);
int child_send(struct child *c, const char *line);     /* 0 = sent; the state is emptied: the next one is its answer */
/* 1 = a new line came (in state) */
int child_poll(struct child *c);
void child_stop(struct child *c);

/* what was read, taken apart into lines: 1 = one came */
static inline int child_lines(struct child *c)
{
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
