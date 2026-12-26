/* See os.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <winsock2.h>
#include <windows.h>
#include <avrt.h>
#include <mmsystem.h>
#include <objbase.h>
#include "os.h"

#define RESTARTED_BY "WAVEOD_RESTARTED_BY"      /* the process that this one takes the place of */

static DWORD_PTR engine_cpu = 1;

static void slashes(char *path)
{
    for (; *path; path++)
        if (*path == '\\')
            *path = '/';
}

void os_start(void)
{
    WSADATA w;
    DWORD type = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
    if (type == FILE_TYPE_UNKNOWN && AttachConsole(ATTACH_PARENT_PROCESS)) {        /* a program with a window has none */
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    } else if (type == FILE_TYPE_UNKNOWN) {     /* started from its icon: what it says is kept, of the last time */
        char path[1024];
        os_base(0, path, sizeof path - 16);
        CreateDirectoryA(path, 0);
        strcat(path, "/log.txt");
        DeleteFileA(path);
        freopen(path, "a", stdout);             /* both at its end, one after the other */
        freopen(path, "a", stderr);
    }
    setvbuf(stdout, 0, _IONBF, 0);              /* there are no line buffers here */
    setvbuf(stderr, 0, _IONBF, 0);
    const char *by = getenv(RESTARTED_BY);
    HANDLE old = by ? OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(by, 0, 10)) : 0;
    if (old) {                                  /* the ports and the card are its own until it ends */
        WaitForSingleObject(old, 10000);
        CloseHandle(old);
    }
    if (by)
        _putenv_s(RESTARTED_BY, "");
    WSAStartup(MAKEWORD(2, 2), &w);
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);        /* as the ASIO drivers want their thread */
    timeBeginPeriod(1);                         /* else a sleep of 2 ms takes 15 */
}

void os_poll(void)
{
    MSG m;
    while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
}

void os_home(char *out, size_t size)
{
    const char *home = getenv("USERPROFILE");
    snprintf(out, size, "%s", home && home[0] ? home : "C:/");
    slashes(out);
}

void os_base(int options, char *out, size_t size)
{
    (void)options;                              /* settings and data in one folder */
    const char *base = getenv("LOCALAPPDATA");
    snprintf(out, size, "%s/waveod-desktop", base && base[0] ? base : ".");
    slashes(out);
}

int os_absolute(const char *path)
{
    return ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' &&
           (path[2] == '/' || path[2] == '\\');
}

int os_beside(char *out, size_t size, const char *name)
{
    char path[1024];
    DWORD n = GetModuleFileNameA(0, path, sizeof path);
    if (!n || n >= sizeof path)
        return -1;
    slashes(path);
    *strrchr(path, '/') = 0;
    return snprintf(out, size, "%s/%s", path, name) >= (int)size ? -1 : access(out, 4);
}

void os_machine_id(char *out, size_t size)
{
    DWORD n = (DWORD)size;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", "MachineGuid",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, 0, out, &n))
        out[0] = 0;
}

uint64_t os_changed(const struct stat *st) { return (uint64_t)st->st_mtime; }
int os_has_screen(void) { return 1; }
void os_keep_files(void) {}                     /* nothing is handed over here unless asked to */

void os_any_cpu(void)
{
    DWORD_PTR mine, all;
    if (GetProcessAffinityMask(GetCurrentProcess(), &mine, &all))
        SetThreadAffinityMask(GetCurrentThread(), mine);
}

/* an argument as the program's start reads it back */
static size_t quoted(char *to, const char *arg)
{
    char *p = to;
    size_t back = 0;
    *p++ = '"';
    for (; *arg; arg++) {
        if (*arg == '\\') {
            back++;
        } else {
            if (*arg == '"')
                for (back++; back; back--)
                    *p++ = '\\';
            back = 0;
        }
        *p++ = *arg;
    }
    for (; back; back--)
        *p++ = '\\';
    *p++ = '"';
    return (size_t)(p - to);
}

void os_restart(char **args)
{
    char program[1024], by[16];
    size_t size = 1, at = 0;
    for (char **a = args; *a; a++)
        size += 2 * strlen(*a) + 3;
    char *line = malloc(size);
    if (!line || !GetModuleFileNameA(0, program, sizeof program))
        return;
    for (char **a = args; *a; a++) {
        if (at)
            line[at++] = ' ';
        at += quoted(line + at, *a);
    }
    line[at] = 0;
    snprintf(by, sizeof by, "%lu", GetCurrentProcessId());
    _putenv_s(RESTARTED_BY, by);
    fflush(0);
    STARTUPINFOA s = { .cb = sizeof s, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = GetStdHandle(STD_INPUT_HANDLE),
                       .hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE), .hStdError = GetStdHandle(STD_ERROR_HANDLE) };
    PROCESS_INFORMATION p;
    if (CreateProcessA(program, line, 0, 0, TRUE, 0, 0, 0, &s, &p))
        ExitProcess(0);
}

int os_engine_cpu(void)
{
    engine_cpu = (DWORD_PTR)1 << (GetCurrentProcessorNumber() & 63);
    return 0;
}

void os_engine_here(void)
{
    DWORD task = 0;
    HANDLE pro = AvSetMmThreadCharacteristicsA("Pro Audio", &task);
    if (pro)
        AvSetMmThreadPriority(pro, AVRT_PRIORITY_CRITICAL);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    SetThreadAffinityMask(GetCurrentThread(), engine_cpu);
}

void os_main_here(void) { SetThreadAffinityMask(GetCurrentThread(), engine_cpu); }

void os_from_page(char *path)
{
    slashes(path);
    if (path[0] == '/' && path[1] && path[2] == ':') {
        memmove(path, path + 1, strlen(path));
        if (!path[2])                           /* C: alone is the folder the program is in there */
            strcpy(path + 2, "/");
    }
}

const char *os_page_root(void) { return "/"; }

int os_drives(char names[][4], int max)
{
    const DWORD there = GetLogicalDrives();
    int n = 0;
    for (int i = 0; i < 26 && n < max; i++)
        if (there >> i & 1)
            snprintf(names[n++], 4, "%c:", 'A' + i);
    return n;
}
