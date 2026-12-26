/* See posix.h. */
#include <errno.h>
#include <string.h>
#include <windows.h>

char *strcasestr(const char *text, const char *what)
{
    const size_t n = strlen(what);
    for (; *text; text++)
        if (!_strnicmp(text, what, n))
            return (char *)text;
    return n ? 0 : (char *)text;
}

int alphasort(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }

int scandir(const char *dir, struct dirent ***list, int (*keep)(const struct dirent *),
            int (*order)(const struct dirent **, const struct dirent **))
{
    DIR *d = opendir(dir);
    struct dirent **all = 0;
    int n = 0, room = 0;
    if (!d)
        return -1;
    for (struct dirent *e; (e = readdir(d));) {
        if (keep && !keep(e))
            continue;
        if (n == room) {
            struct dirent **more = realloc(all, sizeof *all * (size_t)(room = room ? 2 * room : 64));
            if (!more)
                break;
            all = more;
        }
        if (!(all[n] = malloc(sizeof *e)))
            break;
        memcpy(all[n++], e, sizeof *e);
    }
    closedir(d);
    if (n)
        qsort(all, (size_t)n, sizeof *all, (int (*)(const void *, const void *))order);
    *list = all;
    return n;
}

ssize_t pread(int fd, void *to, size_t n, off_t at)
{
    return _lseeki64(fd, at, SEEK_SET) < 0 ? -1 : _read(fd, to, (unsigned)n);
}

ssize_t pwrite(int fd, const void *from, size_t n, off_t at)
{
    return _lseeki64(fd, at, SEEK_SET) < 0 ? -1 : _write(fd, from, (unsigned)n);
}

int setenv(const char *name, const char *value, int over)
{
    return !over && getenv(name) ? 0 : _putenv_s(name, value);
}

int posix_rename(const char *from, const char *to)
{
    if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING))
        return 0;
    errno = EACCES;
    return -1;
}
