/*
 * The web editor in a window of its own: WebUI (third_party/webui) finds the browser that is installed and opens the
 * address without tabs or address bar (Chrome, Edge, Brave...; Firefox gives a plain window). The person's own browser
 * profile is used, so the editor's preferences and the sign-ins of the marketplace and TONE3000 last.
 *
 * Only the window is WebUI's: the page comes from web.c and talks over the WebSocket. Looking for a browser runs
 * programs and takes a while, so it happens in a thread, on every CPU: the program's own loop keeps to one (audio.c),
 * which the browser must not inherit.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "desktop.h"
#include "webui.h"

enum { IDLE, OPENING, FAILED };
static atomic_int state;
static char address[DESKTOP_URL];               /* the thread's while OPENING */

/* the browser outlives the program: the store, the ports and the card must not go with it */
static void keep_files(void)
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

static void *open_it(void *unused)
{
    static size_t window;                       /* kept: WebUI opens it again at each click */
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < CPU_SETSIZE; i++)
        CPU_SET(i, &set);
    sched_setaffinity(0, sizeof set, &set);
    keep_files();
    if (!window) {
        webui_set_config(show_wait_connection, false);      /* the page is ours and does not answer to WebUI */
        webui_set_timeout(0);                   /* else, not answered, WebUI ends for good and opens nothing more */
        window = webui_new_window();
        webui_set_profile(window, "", "");      /* the person's own */
        webui_set_custom_parameters(window, "--no-first-run");      /* in the place of WebUI's: they turn extensions off */
        webui_set_size(window, 1440, 900);
    }
    /* not webui_show: that would try a WebView first */
    state = window && webui_show_browser(window, address, AnyBrowser) ? IDLE : FAILED;
    return 0;
}

int desktop_browser_accepts(const char *url)
{
    static const char plain[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~:/?#[]@%+,=";
    const char *rest = !strncmp(url, "http://", 7) ? url + 7 : !strncmp(url, "https://", 8) ? url + 8 : "";
    return *rest && strlen(url) < sizeof address && !rest[strspn(rest, plain)];
}

void desktop_browser_open(const char *url)
{
    pthread_t t;
    if (state == OPENING || !desktop_browser_accepts(url))
        return;
    snprintf(address, sizeof address, "%s", url);
    state = OPENING;
    if (pthread_create(&t, 0, open_it, 0))
        state = FAILED;
    else
        pthread_detach(t);
}

int desktop_browser_failed(int wait)
{
    while (wait && state == OPENING)
        usleep(20000);
    return state == FAILED;
}
