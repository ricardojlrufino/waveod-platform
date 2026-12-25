/*
 * The panel without the panel: its pedal.c and catalog.c (wavebox/panel/src) against wavebox-x32 over a serial line.
 *   panelcli TTY|- [-- wavebox-x32 args...] < script
 * "-": a pseudo-terminal of its own, and wavebox-x32 started on it (the command after --, --tty added).
 * Script, a line each: ready | state | names N | on MENU 0|1 | model MENU ID | knob MENU K V | preset N | save |
 * wait MS | restart (wavebox-x32 again) | expect MENU ID ON | route MODE SPLIT MERGE | cell MENU CELL |
 * joint N V | expectroute MODE SPLIT MERGE | expectcell MENU CELL | expectjoint N V |
 * add MENU CELL ID | name TEXT | remove BLOCK | expectblock BLOCK MENU CELL | vfx FILE.VFX | vfx - (install it, or nothing; then the box lists the
 * effects again) | expectlist MENU ID (that effect is in the box's list). MENU of the commands above is a block once the box
 * answered the routing
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "pedal.h"
#include "platform/linux/cobs.h"

static int fd = -1, up, frames, bad;
static uint32_t heard;
static uint8_t frame[LINK_FRAME];
static int got, in_frame;
static pid_t child;
static char **box;
static int nbox;

static uint32_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

static int put(const uint8_t *p, int n)
{
    uint8_t out[LINK_FRAME];
    int len = link_encode(p, n, out);
    return write(fd, out, (size_t)len) == len;
}

static int send_it(const uint8_t *p, int n) { return up && put(p, n); }

static void poll_link(void)
{
    static uint32_t pinged;
    uint8_t in[1024];
    int status;
    if (child > 0 && waitpid(child, &status, WNOHANG) == child) {
        printf("FAIL: wavebox-x32 ended (%s %d)\n", WIFSIGNALED(status) ? "signal" : "status",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
        exit(1);
    }
    ssize_t n = read(fd, in, sizeof in);
    for (ssize_t i = 0; i < n; i++) {
        if (!in[i]) {
            if (in_frame && got) {
                int len = link_decode(frame, got);
                if (len > 0) {
                    heard = now();
                    up = 1;
                    if (len > 1) {
                        frames++;
                        pedal_packet(frame, len);
                    }
                } else {
                    bad++;
                }
                in_frame = 0;
            } else {
                in_frame = 1;
            }
            got = 0;
        } else if (in_frame) {
            if (got == (int)sizeof frame)
                in_frame = got = 0;
            else
                frame[got++] = in[i];
        }
    }
    if (up && now() - heard > LINK_LOST_MS)
        up = 0;
    if (now() - pinged >= LINK_PING_MS) {
        uint8_t ping = LINK_PING;
        pinged = now();
        put(&ping, 1);
    }
    pedal_linked(up, now());
    pedal_poll(now(), send_it);
}

static void run(int ms)
{
    for (uint32_t t = now(); (int)(now() - t) < ms; usleep(3000))
        poll_link();
}

static void start_box(void)
{
    char *args[64];
    int n = 0;
    for (; n < nbox; n++)
        args[n] = box[n];
    args[n++] = "--tty";
    args[n++] = ptsname(fd);
    args[n] = 0;
    if (!(child = fork())) {
        close(fd);
        execvp(args[0], args);
        perror(args[0]);
        _exit(1);
    }
}

static void stop_box(void)
{
    if (child > 0) {
        kill(child, SIGTERM);
        waitpid(child, 0, 0);
        child = 0;
    }
}

static int settle(void)
{
    uint32_t t = now();
    for (run(100); now() - t < 60000 && !(pedal.ready && pedal_synced()); run(50))
        ;
    run(200);
    return pedal.ready;
}

static void state(void)
{
    printf("preset %d '%s' changed %d cost %d:", pedal.preset + 1, pedal.name, pedal.changed, pedal_cost());
    for (int i = 0; i < CAT_MENUS; i++) {
        int m = pedal.order[i];
        const struct cat_effect *e = pedal_effect(m);
        
        if (pedal.present[m])
            printf(" %s[%d:%08x]%s", e ? e->name : "?", m, (unsigned)pedal.id[m], pedal.on[m] ? "*" : "");
    }
    if (pedal.routed) {
        const struct pedal_route *r = &pedal.route;
        static const char *modes[] = { "series", "parallel", "dual" };
        printf(" | %s %d-%d joints %d %d %d %d %d %d cells", modes[r->mode < 3 ? r->mode : 0], r->split, r->merge,
               r->joint[0], r->joint[1], r->joint[2], r->joint[3], r->joint[4], r->joint[5]);
        for (int i = 0; i < CAT_MENUS; i++)
            if (r->cell[i] != 0xff)
                printf(" %d:m%d@%d", i, r->menu[i], r->cell[i]);
    }
    printf("\n");
}

int main(int argc, char **argv)
{
    static char room[220 * 1024];
    setvbuf(stdout, 0, _IOLBF, 0);
    if (argc < 2)
        return 2;
    if (!strcmp(argv[1], "-")) {
        fd = posix_openpt(O_RDWR | O_NOCTTY);
        if (fd < 0 || grantpt(fd) || unlockpt(fd))
            return perror("pty"), 1;
        struct termios t;
        tcgetattr(fd, &t);
        cfmakeraw(&t);
        tcsetattr(fd, TCSANOW, &t);
        fcntl(fd, F_SETFL, O_NONBLOCK);
        box = argv + 3;
        nbox = argc - 3;
        start_box();
    } else if ((fd = open(argv[1], O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0) {
        return perror(argv[1]), 1;
    }
    pedal_memory(room, sizeof room);
    char line[128];
    int a, b, c, failed = 0;
    unsigned id;
    float f;
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "ready", 5)) {
            uint32_t t = now();
            int ok = settle();
            printf("ready %d in %u ms\n", ok, now() - t);
            failed |= !ok;
            run(3000);                          /* the installed effects, block by block */
        } else if (!strncmp(line, "state", 5)) {
            settle();
            state();
        } else if (sscanf(line, "names %d", &a) == 1) {
            run(2000);
            for (int i = 0; i < a; i++)
                printf("  %02d %s\n", i + 1, pedal.names[i]);
        } else if (sscanf(line, "on %d %d", &a, &b) == 2) {
            pedal_on(a, b);
            settle();
        } else if (sscanf(line, "model %d %x", &a, &id) == 2) {
            settle();
            const struct cat_effect *e = 0;
            for (int i = 0; i < pedal_effects(pedal_kind(a)); i++)
                if (pedal_effect_at(pedal_kind(a), i)->id == id)
                    e = pedal_effect_at(pedal_kind(a), i);
            if (e) {
                pedal_model(a, e);
                settle();
            } else {
                printf("FAIL: menu %d has no %08x\n", a, id);
                failed = 1;
            }
        } else if (sscanf(line, "route %d %d %d", &a, &b, &c) == 3) {
            settle();
            struct pedal_route r = pedal.route;
            r.mode = (uint8_t)a;
            r.split = (uint8_t)b;
            r.merge = (uint8_t)c;
            pedal_set_route(&r);
            settle();
        } else if (sscanf(line, "cell %d %d", &a, &b) == 2) {   /* a menu's block to a cell, swapping */
            settle();
            struct pedal_route r = pedal.route;
            for (int i = 0; i < CAT_MENUS; i++)
                if (r.cell[i] == b)
                    r.cell[i] = r.cell[a];
            r.cell[a] = (uint8_t)b;
            pedal_set_route(&r);
            settle();
        } else if (sscanf(line, "joint %d %d", &a, &b) == 2) {
            settle();
            struct pedal_route r = pedal.route;
            r.joint[a] = (uint8_t)b;
            pedal_set_route(&r);
            settle();
        } else if (sscanf(line, "add %d %d %x", &a, &b, &id) == 3) {   /* MENU CELL ID: a new block */
            settle();
            const struct cat_effect *e = 0;
            for (int i = 0; i < pedal_effects(a); i++)
                if (pedal_effect_at(a, i)->id == id)
                    e = pedal_effect_at(a, i);
            int block = e ? pedal_add(a, b, e) : -1;
            settle();
            printf("added menu %d at %d: block %d %s\n", a, b, block, block >= 0 ? "ok" : "FAIL");
            failed |= block < 0;
        } else if (sscanf(line, "remove %d", &a) == 1) {
            settle();
            pedal_remove(a);
            settle();
        } else if (sscanf(line, "expectblock %d %d %d", &a, &b, &c) == 3) {     /* BLOCK MENU CELL; -1 -1 = free */
            settle();
            int ok = pedal_kind(a) == b && (b < 0 ? !pedal.present[a] : pedal.route.cell[a] == c && pedal.present[a]);
            printf("expectblock %d %d %d: %s\n", a, b, c, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (sscanf(line, "expectroute %d %d %d", &a, &b, &c) == 3) {
            settle();
            int ok = pedal.routed && pedal.route.mode == a && pedal.route.split == b && pedal.route.merge == c;
            printf("expectroute %d %d %d: %s\n", a, b, c, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (sscanf(line, "expectjoint %d %d", &a, &b) == 2) {
            settle();
            int ok = pedal.routed && pedal.route.joint[a] == b;
            printf("expectjoint %d %d: %s\n", a, b, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (sscanf(line, "expectcell %d %d", &a, &b) == 2) {
            settle();
            int ok = pedal.routed && pedal.route.cell[a] == b;
            printf("expectcell %d %d: %s\n", a, b, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (sscanf(line, "knob %d %d %f", &a, &b, &f) == 3) {
            pedal_knob(a, b, f);
            settle();
        } else if (sscanf(line, "preset %d", &a) == 1) {
            pedal_select(a - 1);
            run(500);
            settle();
        } else if (!strncmp(line, "name ", 5)) {          /* name TEXT: the preset's name, kept by the next save */
            line[strcspn(line, "\r\n")] = 0;
            snprintf(pedal.name, 16, "%s", line + 5);
        } else if (!strncmp(line, "save", 4)) {
            settle();
            pedal.saved = 0;
            pedal_save();
            run(1500);
            printf("saved %d\n", pedal.saved);
            failed |= !pedal.saved;
        } else if (sscanf(line, "list %d", &a) == 1) {
            run(1000);
            for (int i = 0; i < pedal_effects(a); i++)
                if (pedal_installed(a, pedal_effect_at(a, i)->id))
                    printf("  installed: %s %08x (%s, cost %d)\n", pedal_effect_at(a, i)->name,
                           (unsigned)pedal_effect_at(a, i)->id, pedal_effect_at(a, i)->type, pedal_effect_at(a, i)->cost);
        } else if (sscanf(line, "expect %d %x %d", &a, &id, &b) == 3) {
            settle();
            int ok = pedal.id[a] == id && pedal.on[a] == b;
            printf("expect %d %08x %d: %s\n", a, id, b, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (sscanf(line, "wait %d", &a) == 1) {
            run(a);
        } else if (!strncmp(line, "vfx ", 4)) {
            static uint8_t file[PEDAL_FILE];
            line[strcspn(line, "\r\n")] = 0;
            FILE *f = line[4] == '-' ? 0 : fopen(line + 4, "rb");
            int len = f ? (int)fread(file, 1, sizeof file, f) : 0;
            if (f)
                fclose(f);
            unsigned before = pedal_lists_read();
            settle();
            if (len)
                pedal_install(file, len);
            uint32_t t = now();
            while (pedal.job && now() - t < 60000)
                run(50);
            if (len)
                printf("install: %d bytes, error '%s', %d%%\n", len, pedal.error, pedal.percent);
            int ok = !pedal.error[0];
            if (ok) {
                pedal_restart();
                for (t = now(); (pedal.job || pedal_lists_read() == before) && now() - t < 60000; )
                    run(50);
                ok = !pedal.job && pedal_lists_read() != before;
                printf("reload: lists read %u -> %u: %s\n", before, pedal_lists_read(), ok ? "ok" : "FAIL");
            }
            failed |= !ok;
        } else if (sscanf(line, "expectlist %d %x", &a, &id) == 2) {
            settle();
            int ok = pedal_installed(a, id);
            printf("expectlist %d %08x: %s\n", a, id, ok ? "ok" : "FAIL");
            failed |= !ok;
        } else if (!strncmp(line, "restart", 7)) {
            stop_box();
            up = 0;
            pedal_linked(0, now());
            start_box();
        }
    }
    printf("%d packets, %d bad frames: %s\n", frames, bad, failed ? "FAILED" : "ok");
    stop_box();
    return failed;
}
