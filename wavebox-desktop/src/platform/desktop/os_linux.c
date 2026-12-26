/* See os.h. */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "os.h"

#define RT_PRIORITY 70

static cpu_set_t engine_cpu;

void os_start(void) { setvbuf(stdout, 0, _IOLBF, 0); }
void os_poll(void) {}

void os_home(char *out, size_t size)
{
    const char *home = getenv("HOME");
    snprintf(out, size, "%s", home && home[0] ? home : "/");
}

void os_base(int options, char *out, size_t size)
{
    const char *x = getenv(options ? "XDG_CONFIG_HOME" : "XDG_DATA_HOME"), *home = getenv("HOME");
    if (x && x[0] == '/')
        snprintf(out, size, "%s/waveod-desktop", x);
    else
        snprintf(out, size, "%s/%s/waveod-desktop", home ? home : ".", options ? ".config" : ".local/share");
}

int os_absolute(const char *path) { return path[0] == '/'; }

int os_beside(char *out, size_t size, const char *name)
{
    char path[1024];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    char *slash = n > 0 ? (path[n] = 0, strrchr(path, '/')) : 0;
    if (!slash)
        return -1;
    *slash = 0;
    return snprintf(out, size, "%s/%s", path, name) >= (int)size ? -1 : access(out, R_OK);
}

void os_machine_id(char *out, size_t size)
{
    FILE *f = fopen("/etc/machine-id", "r");
    if (!f)
        f = fopen("/var/lib/dbus/machine-id", "r");
    if (!f || !fgets(out, (int)size, f))
        out[0] = 0;
    if (f)
        fclose(f);
    out[strcspn(out, " \r\n")] = 0;
}

uint64_t os_changed(const struct stat *st) { return (uint64_t)st->st_mtim.tv_sec * 1000000000u + (uint64_t)st->st_mtim.tv_nsec; }
int os_has_screen(void) { return getenv("DISPLAY") || getenv("WAYLAND_DISPLAY"); }

void os_keep_files(void)
{
    DIR *d = opendir("/proc/self/fd");
    for (struct dirent *e; d && (e = readdir(d));) {
        int fd = atoi(e->d_name), flags = fd > 2 ? fcntl(fd, F_GETFD) : -1;
        if (flags >= 0)
            fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
    if (d)
        closedir(d);
}

void os_any_cpu(void)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < CPU_SETSIZE; i++)
        CPU_SET(i, &set);
    sched_setaffinity(0, sizeof set, &set);
}

void os_restart(char **args)
{
    fflush(0);
    for (int fd = 3; fd < 1024; fd++)           /* the ports and the card are the new one's */
        close(fd);
    execv("/proc/self/exe", args);
}

static void *nothing(void *unused) { return 0; }

int os_engine_cpu(void)
{
    const struct sched_param rt = { .sched_priority = RT_PRIORITY };
    pthread_attr_t attr;
    pthread_t t;
    CPU_ZERO(&engine_cpu);
    CPU_SET(sched_getcpu(), &engine_cpu);
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &rt);
    const int e = pthread_create(&t, &attr, nothing, 0);        /* whether it may */
    pthread_attr_destroy(&attr);
    if (!e)
        pthread_join(t, 0);
    return e;
}

void os_engine_here(void)
{
    const struct sched_param rt = { .sched_priority = RT_PRIORITY };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &rt);
    pthread_setaffinity_np(pthread_self(), sizeof engine_cpu, &engine_cpu);
}

void os_main_here(void) { sched_setaffinity(0, sizeof engine_cpu, &engine_cpu); }

void os_from_page(char *path) {}
const char *os_page_root(void) { return ""; }
int os_drives(char names[][4], int max) { return 0; }
