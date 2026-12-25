/* kmsg(): a line into the kernel log, so it shows in dmesg (and in the journal): root writes /dev/kmsg; the
 * panel's log tab gets it too.
 * Levels are the kernel's: 3 error, 4 warning, 6 info. Quiet if /dev/kmsg is not there (a test on the PC). */
#ifndef PLATFORM_LINUX_KMSG_H
#define PLATFORM_LINUX_KMSG_H

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void panel_log(const char *text);        /* link.c: the panel gets it as "!log <text>", if the panel is open */

static inline void kmsg(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static inline void kmsg(int level, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    int n = snprintf(line, sizeof line, "<%d>wavebox: ", level);
    if (n < 0)
        return;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - n - 1, fmt, ap);
    va_end(ap);
    if (m < 0)
        return;
    n += m < (int)(sizeof line - n - 1) ? m : (int)(sizeof line - n - 2);
    line[n++] = '\n';
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)!write(fd, line, (size_t)n);
        close(fd);
    }
    line[n - 1] = 0;
    panel_log(line + 3);                    /* the same line, to the panel's log tab (after "<N>") */
}

#endif
