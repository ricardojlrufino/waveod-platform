/* What the program's sources use of POSIX that MinGW does not have, put before each of them (CMakeLists.txt); posix.c.
   Names of files are UTF-8: the manifest (waveod.manifest) makes it the program's code page. */
#pragma once

#include <direct.h>
#include <dirent.h>
#include <io.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>

char *strcasestr(const char *text, const char *what);
int scandir(const char *dir, struct dirent ***list, int (*keep)(const struct dirent *),
            int (*order)(const struct dirent **, const struct dirent **));
int alphasort(const struct dirent **a, const struct dirent **b);
ssize_t pread(int fd, void *to, size_t n, off_t at);            /* the file's place moves: one thread only */
ssize_t pwrite(int fd, const void *from, size_t n, off_t at);
int setenv(const char *name, const char *value, int over);
int posix_rename(const char *from, const char *to);             /* over what is there */

#define rename posix_rename
#define mkdir(path, mode) _mkdir(path)
