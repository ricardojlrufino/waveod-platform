/* See child.h. python3 is python/python.exe beside the program, or else the one that is installed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "child.h"
#include "os.h"

/* child.h's numbers are handles here, which fit an int */
static HANDLE handle(intptr_t n) { return (HANDLE)n; }

int child_running(const struct child *c) { return c->pid > 0; }

static void end(struct child *c)
{
    if (c->pid > 0) {
        CloseHandle(handle(c->to));
        CloseHandle(handle(c->from));
        TerminateProcess(handle(c->pid), 1);
        CloseHandle(handle(c->pid));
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

static int start(const char *python, const char *path, const char *a, const char *b, HANDLE in, HANDLE out, HANDLE *process)
{
    static char line[4096];
    HANDLE given[] = { in, out };
    SIZE_T size = 0;
    PROCESS_INFORMATION p;
    STARTUPINFOEXA s = { .StartupInfo = { .cb = sizeof s, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = in, .hStdOutput = out } };
    if (snprintf(line, sizeof line, "%s -B \"%s\" \"%s\" \"%s\"", python, path, a, b) >= (int)sizeof line)
        return -1;
    InitializeProcThreadAttributeList(0, 1, 0, &size);
    s.lpAttributeList = malloc(size);           /* only these two are handed over */
    int ok = s.lpAttributeList && InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &size) &&
             UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, sizeof given, 0, 0) &&
             CreateProcessA(0, line, 0, 0, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, 0, 0, &s.StartupInfo, &p);
    free(s.lpAttributeList);
    if (!ok)
        return -1;
    CloseHandle(p.hThread);
    *process = p.hProcess;
    return 0;
}

const char *child_start(struct child *c, const char *script, const char *a, const char *b)
{
    char name[64], path[1024], own[1024], python[1030];
    SECURITY_ATTRIBUTES share = { sizeof share, 0, TRUE };
    HANDLE in[2], out[2], process;
    child_stop(c);
    snprintf(name, sizeof name, "t3k/%s", script);
    if (os_beside(path, sizeof path, name))
        return "its helper is not beside the program";
    if (!c->state && !((c->state = calloc(1, CHILD_MAX)) && (c->reading = malloc(CHILD_MAX))))
        return "out of memory";
    if (!CreatePipe(&in[0], &in[1], &share, 0))
        return "it could not be started";
    if (!CreatePipe(&out[0], &out[1], &share, 0)) {
        CloseHandle(in[0]), CloseHandle(in[1]);
        return "it could not be started";
    }
    SetHandleInformation(in[1], HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out[0], HANDLE_FLAG_INHERIT, 0);
    snprintf(python, sizeof python, "\"%s\"", os_beside(own, sizeof own, "python/python.exe") ? "py.exe" : own);
    int failed = start(python, path, a, b, in[0], out[1], &process) && start("python.exe", path, a, b, in[0], out[1], &process);
    CloseHandle(in[0]), CloseHandle(out[1]);
    if (failed) {
        CloseHandle(in[1]), CloseHandle(out[0]);
        return "it needs Python 3, which is not installed";
    }
    c->pid = (pid_t)(intptr_t)process, c->to = (int)(intptr_t)in[1], c->from = (int)(intptr_t)out[0];
    return 0;
}

int child_send(struct child *c, const char *line)
{
    const DWORD n = (DWORD)strlen(line);
    DWORD done;
    if (c->pid <= 0 || !WriteFile(handle(c->to), line, n, &done, 0) || done != n || !WriteFile(handle(c->to), "\n", 1, &done, 0))
        return -1;
    c->state[c->len = 0] = 0;
    return 0;
}

int child_poll(struct child *c)
{
    DWORD there = 0, n = 0;
    if (c->pid <= 0)
        return 0;
    if (!PeekNamedPipe(handle(c->from), 0, 0, 0, &there, 0)) {      /* it ended by itself */
        end(c);
        c->len = (uint32_t)snprintf(c->state, CHILD_MAX, "{\"state\":\"error\",\"error\":\"helper_ended\"}");
        return 1;
    }
    if (!there || !ReadFile(handle(c->from), c->reading + c->have, CHILD_MAX - 1 - c->have, &n, 0))
        return 0;
    c->have += (uint32_t)n;
    return child_lines(c);
}
