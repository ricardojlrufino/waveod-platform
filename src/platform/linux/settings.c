/*
 * The settings screen of the panel (ESP32): the gains and volumes of the sound interfaces, the network, the disk and
 * what this program is. The panel asks over the serial line, in text between the editor's frames (as the "!cpu" the
 * other way):
 *     #cfg get              answer: one line, "!cfg|key=value|key=value..."
 *     #cfg set KEY VALUE    sets it now, answers as get
 *     #cfg save             keeps the values in wavebox.conf, which run-box.sh reads when it starts
 * Keys: restart (set only: box = reboot the wavebox), card (set only: auto or gp150: runs "./waveboxctl auto|loop", which restarts this program),
 * chans (set only: IN:OUT_L,OUT_R, e.g. 7:5,6, runs "./waveboxctl chans IN OUT_L,OUT_R"), in and out (the channels in wavebox.conf: 7 and 5,6),
 * ingain outgain (this program's gains) av (the box's analog output) mic pcm (the Momix-Cab's capture and
 * playback volume), 0..100. Main thread only: the mixers go through the ALSA library, no process is started but "iw".
 */
#define _GNU_SOURCE
#include <math.h>
#include <alsa/asoundlib.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "linux.h"

#if defined(__has_include)
#if __has_include("waveod_version.h")
#include "waveod_version.h"
#endif
#endif
#ifndef WAVEOD_VERSION
#define WAVEOD_VERSION "dev"
#endif

#define AV_CARD  "aq222"            /* the box's analog output (stv3000-audio.sh routes it) */
#define AV_MIXER "ACODEC"
#define MOMIX    "MomixCab"

static const char *conf_path = "wavebox.conf", *nam_dir;

void settings_init(const char *conf, const char *nam)
{
    if (conf)
        conf_path = conf;
    nam_dir = nam;
}

/* ---- the ALSA mixers: percent of the raw range, as amixer's "80%" ---- */

/* -1 = no such card or control; else the volume in percent. set >= 0 sets it first (and turns it on) */
static int volume(const char *card, const char *name, int capture, int set)
{
    char hw[40];
    snd_mixer_t *m;
    snd_mixer_selem_id_t *id;
    int result = -1;
    snprintf(hw, sizeof hw, "hw:%s", card);
    if (snd_mixer_open(&m, 0) < 0)
        return -1;
    if (snd_mixer_attach(m, hw) < 0 || snd_mixer_selem_register(m, 0, 0) < 0 || snd_mixer_load(m) < 0)
        goto out;
    snd_mixer_selem_id_alloca(&id);
    snd_mixer_selem_id_set_index(id, 0);
    snd_mixer_selem_id_set_name(id, name);
    snd_mixer_elem_t *e = snd_mixer_find_selem(m, id);
    if (!e)
        goto out;
    long lo, hi, v;
    int err = capture ? snd_mixer_selem_get_capture_volume_range(e, &lo, &hi)
                      : snd_mixer_selem_get_playback_volume_range(e, &lo, &hi);
    if (err < 0 || hi <= lo)
        goto out;
    if (set >= 0) {
        long raw = lo + (hi - lo) * (set > 100 ? 100 : set) / 100;
        if (capture) {
            snd_mixer_selem_set_capture_volume_all(e, raw);
            if (snd_mixer_selem_has_capture_switch(e))
                snd_mixer_selem_set_capture_switch_all(e, 1);
        } else {
            snd_mixer_selem_set_playback_volume_all(e, raw);
            if (snd_mixer_selem_has_playback_switch(e))
                snd_mixer_selem_set_playback_switch_all(e, 1);
        }
    }
    for (int c = 0; c <= SND_MIXER_SCHN_LAST; c++) {
        snd_mixer_selem_channel_id_t ch = (snd_mixer_selem_channel_id_t)c;
        if (capture ? snd_mixer_selem_has_capture_channel(e, ch) : snd_mixer_selem_has_playback_channel(e, ch)) {
            if ((capture ? snd_mixer_selem_get_capture_volume(e, ch, &v) : snd_mixer_selem_get_playback_volume(e, ch, &v)) < 0)
                goto out;
            result = (int)((v - lo) * 100 + (hi - lo) / 2) / (int)(hi - lo);
            break;
        }
    }
out:
    snd_mixer_close(m);
    return result;
}

/* ---- wavebox.conf: KEY=value, the rest of the line (a comment) kept ---- */

static void conf_set(const char *key, const char *value)
{
    static char text[8192], out[8192 + 128];
    size_t len = 0, klen = strlen(key);
    FILE *f = fopen(conf_path, "r");
    if (f) {
        len = fread(text, 1, sizeof text - 1, f);
        fclose(f);
    }
    text[len] = 0;
    int n = 0, found = 0;
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        size_t l = end ? (size_t)(end - line) : strlen(line);
        if (!found && l > klen && !strncmp(line, key, klen) && line[klen] == '=') {
            size_t v = klen + 1;
            while (v < l && line[v] != ' ' && line[v] != '\t')
                v++;
            n += snprintf(out + n, sizeof out - (size_t)n, "%s=%s%.*s\n", key, value, (int)(l - v), line + v);
            found = 1;
        } else {
            n += snprintf(out + n, sizeof out - (size_t)n, "%.*s\n", (int)l, line);
        }
        line += l + (end ? 1 : 0);
    }
    if (!found)
        n += snprintf(out + n, sizeof out - (size_t)n, "%s=%s\n", key, value);
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", conf_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    int ok = write(fd, out, (size_t)n) == n && !fsync(fd);     /* the root file system commits every 180 s */
    close(fd);
    if (ok)
        rename(tmp, conf_path);
    else
        unlink(tmp);
}

/* the value of KEY in wavebox.conf, up to the first blank; "" if there is none */
static void conf_get(const char *key, char *value, size_t size)
{
    char line[256];
    size_t klen = strlen(key);
    FILE *f = fopen(conf_path, "r");
    value[0] = 0;
    if (!f)
        return;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, klen) && line[klen] == '=') {
            snprintf(value, size, "%s", line + klen + 1);
            value[strcspn(value, " \t\r\n")] = 0;
            break;
        }
    fclose(f);
}

/* SIGHUP (waveboxctl plug, card, chans, loop, direct, momix): the card and its channels from wavebox.conf, taken in
   place. The same as run-box.sh gives at a start: with AV=only the card's outputs are the AV's 1,2 */
void settings_reload_card(void)
{
    char card[64], in[16], outs[32], av[16];
    int i = 0, l = 0, r = 0;
    conf_get("CARD", card, sizeof card);
    conf_get("IN", in, sizeof in);
    conf_get("OUT", outs, sizeof outs);
    conf_get("AV", av, sizeof av);
    if (sscanf(in, "%d", &i) != 1 || sscanf(outs, "%d,%d", &l, &r) != 2 || i < 1 || l < 1 || r < 1) {
        printf("audio: wavebox.conf has no channels (IN %s, OUT %s): card kept\n", in, outs);
        return;
    }
    if (!strcmp(av, "only"))
        l = 1, r = 2;
    if (!audio_switch(card, i - 1, l - 1, r - 1))
        printf("audio: wavebox.conf has no card (CARD %s): card kept\n", card);
}

/* what the panel offers for the card: auto | gp150 | momix (sound only out of the box's AV) | momixusb; any other card
   waveod uses (waveboxctl card NAME) shows as gp150 */
static const char *card_mode(void)
{
    char v[32];
    conf_get("AUTO", v, sizeof v);
    if (!strcmp(v, "1"))
        return "auto";
    return "gp150";                              /* a card for good (waveboxctl card NAME) also shows as gp150 */
}

/* the "waveboxctl" command does it, and restarts this program: it is started on its own, so it outlives it */
static void choose_card(const char *mode)
{
    const char *cmd = !strcmp(mode, "auto")    ? "./waveboxctl auto"
                      : !strcmp(mode, "gp150") ? "./waveboxctl loop" : 0;
    char line[96];
    if (!cmd || !strcmp(mode, card_mode()))
        return;
    snprintf(line, sizeof line, "setsid %s >/dev/null 2>&1 </dev/null &", cmd);
    if (system(line) < 0)
        perror("settings: waveod");
}

/* the box restarts: the disk is written first (the root file system commits every 180 s), the answer goes out, then
   systemctl, from a shell of its own. The wavebox.service brings this program back */
static void restart_box(void)
{
    sync();
    if (system("setsid sh -c 'sleep 1; systemctl reboot' >/dev/null 2>&1 </dev/null &") < 0)
        perror("settings: reboot");
}

/* ---- what the panel is told ---- */

static char *out;
static int out_n, out_size;

static void add(const char *key, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(const char *key, const char *fmt, ...)
{
    char value[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(value, sizeof value, fmt, ap);
    va_end(ap);
    for (char *c = value; *c; c++)
        if (*c == '|' || *c == '\n' || *c == '\r')
            *c = '/';
    if (out_n + (int)strlen(key) + (int)strlen(value) + 4 < out_size)
        out_n += snprintf(out + out_n, (size_t)(out_size - out_n), "|%s=%s", key, value);
}

static void readline(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    buf[0] = 0;
    if (f) {
        if (fgets(buf, (int)size, f))
            buf[strcspn(buf, "\r\n")] = 0;
        fclose(f);
    }
}

static void iface(const char *name, char *ip, size_t ip_size, char *mac, size_t mac_size, int *link)
{
    char path[96], state[16];
    struct ifaddrs *all, *a;
    ip[0] = mac[0] = 0;
    snprintf(path, sizeof path, "/sys/class/net/%s/address", name);
    readline(path, mac, mac_size);
    snprintf(path, sizeof path, "/sys/class/net/%s/operstate", name);
    readline(path, state, sizeof state);
    *link = !strcmp(state, "up");
    if (getifaddrs(&all))
        return;
    for (a = all; a; a = a->ifa_next)
        if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && !strcmp(a->ifa_name, name)) {
            inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr, ip, (socklen_t)ip_size);
            break;
        }
    freeifaddrs(all);
}

/* the Wi-Fi interface is the one /proc/net/wireless lists; the network and the signal come from iw, every 5 s */
static void wifi(char *name, size_t name_size, char *ssid, size_t ssid_size, int *dbm)
{
    static char kept_ssid[64], kept_name[16] = "wlan0";
    static int kept_dbm;
    static time_t at;
    time_t now = time(0);
    if (!at || now - at >= 5) {
        char line[256];
        FILE *f = fopen("/proc/net/wireless", "r");
        at = now;
        if (f) {
            for (int i = 0; fgets(line, sizeof line, f); i++)
                if (i >= 2) {
                    char *colon = strchr(line, ':');
                    char *start = line;
                    while (*start == ' ')
                        start++;
                    if (colon && colon - start < (long)sizeof kept_name) {
                        snprintf(kept_name, sizeof kept_name, "%.*s", (int)(colon - start), start);
                        break;
                    }
                }
            fclose(f);
        }
        kept_ssid[0] = 0;
        kept_dbm = 0;
        snprintf(line, sizeof line, "iw dev %s link 2>/dev/null", kept_name);
        f = popen(line, "r");
        if (f) {
            while (fgets(line, sizeof line, f)) {
                char *p = strstr(line, "SSID: ");
                if (p) {
                    snprintf(kept_ssid, sizeof kept_ssid, "%s", p + 6);
                    kept_ssid[strcspn(kept_ssid, "\r\n")] = 0;
                }
                if ((p = strstr(line, "signal: ")))
                    kept_dbm = atoi(p + 8);
            }
            pclose(f);
        }
    }
    snprintf(name, name_size, "%s", kept_name);
    snprintf(ssid, ssid_size, "%s", kept_ssid);
    *dbm = kept_dbm;
}

/* a wireless interface is there: a kernel without the driver of the box's Wi-Fi has none (and /proc/net/wireless all the same) */
static int has_wifi(void)
{
    char path[300];
    int found = 0;
    DIR *d = opendir("/sys/class/net");
    if (!d)
        return 0;
    for (struct dirent *e; !found && (e = readdir(d));) {
        snprintf(path, sizeof path, "/sys/class/net/%s/phy80211", e->d_name);
        found = e->d_name[0] != '.' && !access(path, F_OK);
        if (!found && e->d_name[0] != '.') {
            snprintf(path, sizeof path, "/sys/class/net/%s/wireless", e->d_name);
            found = !access(path, F_OK);
        }
    }
    closedir(d);
    return found;
}

static void meminfo(long *total_kb, long *available_kb)
{
    char line[128];
    FILE *f = fopen("/proc/meminfo", "r");
    *total_kb = *available_kb = 0;
    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        sscanf(line, "MemTotal: %ld", total_kb);
        sscanf(line, "MemAvailable: %ld", available_kb);
    }
    fclose(f);
}

/* "avmode" also|only|off: the sound out of the AV and the card, the AV alone, the card alone (waveboxctl av; restarts this program) */
static void choose_av(const char *value)
{
    char line[96];
    if (strcmp(value, "also") && strcmp(value, "only") && strcmp(value, "off"))
        return;
    snprintf(line, sizeof line, "setsid ./waveboxctl av %s >/dev/null 2>&1 </dev/null &", value);
    if (system(line) < 0)
        perror("settings: waveod");
}

/* the mixer of the card in use: its capture (capture = 1) or playback volume in percent, -1 = the card has none.
   The names cards use: Capture (or Mic), Master (or PCM) */
static int card_volume(int capture, int set)
{
    static const char *const capture_names[] = { "Capture", "Mic" }, *const play_names[] = { "Master", "PCM" };
    const char *const *names = capture ? capture_names : play_names;
    const char *card, *outcard;
    audio_cards(&card, &outcard);
    if (!card)
        return -1;
    for (unsigned i = 0; i < 2; i++) {
        int v = volume(card, names[i], capture, set);
        if (v >= 0)
            return v;
    }
    return -1;
}

/* the panel's level: dB below full scale; "clip" = the signal was cut */
static void add_level(const char *key, float peak, int clipped)
{
    if (clipped)
        add(key, "clip");
    else
        add(key, "%.0f", peak > 1e-3f ? 20.0 * log10((double)peak) : -60.0);
}

static void report(void)
{
    char ip[48], mac[24], name[16], ssid[64], text[64], chan[16], outs[32];
    int link, dbm;
    float in, outg;
    audio_gains(&in, &outg);
    add("ingain", "%.2f", (double)in);
    add("outgain", "%.2f", (double)outg);
    add("av", "%d", volume(AV_CARD, AV_MIXER, 0, -1));
    add("mic", "%d", volume(MOMIX, "Mic", 1, -1));
    add("pcm", "%d", volume(MOMIX, "PCM", 0, -1));
    add("hwin", "%d", card_volume(1, -1));                 /* the card in use's own mixer, -1 = none */
    add("hwout", "%d", card_volume(0, -1));
    static struct timespec last;                           /* the panel asks every 1.5 s; after a pause the peaks are old */
    struct timespec t;
    float lin, lout;
    clock_gettime(CLOCK_MONOTONIC, &t);
    audio_headroom(&lin, &lout);
    if (t.tv_sec - last.tv_sec > 4)
        lin = lout = 0.0f;
    last = t;
    add_level("lin", lin, lin >= 0.999f);                  /* the card's own converter: no gain here can mend it */
    add_level("lout", lout, lout > 1.0f);
    char avm[16];                                          /* where the sound goes: also (AV and card), only (AV), off (card) */
    conf_get("AV", avm, sizeof avm);
    add("avmode", "%s", avm);
    const char *card, *outcard;
    audio_cards(&card, &outcard);
    add("card", "%s", card ? card : "nenhuma");
    add("outcard", "%s", outcard ? outcard : card ? card : "nenhuma");
    add("cardup", "%d", audio_card_up());
    add("plugging", "%d", audio_plugging());   /* the panel: AUDIO CONNECTING... while waveboxctl plug changes the card */
    add("cardrate", "%u", audio_rate());          /* 44100: the panel warns that the card is converted */
    add("mode", "%s", card_mode());
    /* the channels in wavebox.conf (the next start, or the one running): IN "7", OUT "5,6" */
    conf_get("IN", chan, sizeof chan);
    conf_get("OUT", outs, sizeof outs);
    add("in", "%s", chan);
    add("out", "%s", outs);

    wifi(name, sizeof name, ssid, sizeof ssid, &dbm);
    iface(name, ip, sizeof ip, mac, sizeof mac, &link);
    add("whw", "%d", has_wifi());                 /* 0: the panel says there is no driver, and offers no network */
    add("wssid", "%s", ssid);
    add("wdbm", "%d", dbm);
    add("wip", "%s", ip);
    add("wmac", "%s", mac);
    add("wlink", "%d", link);
    iface("eth0", ip, sizeof ip, mac, sizeof mac, &link);
    snprintf(text, sizeof text, "/sys/class/net/eth0/carrier");
    char carrier[8];
    readline(text, carrier, sizeof carrier);
    add("eip", "%s", ip);
    add("emac", "%s", mac);
    add("elink", "%d", link && carrier[0] == '1');

    struct statvfs fs;
    if (!statvfs("/", &fs)) {
        add("dtotal", "%lu", (unsigned long)((unsigned long long)fs.f_blocks * fs.f_frsize / 1048576u));
        add("dfree", "%lu", (unsigned long)((unsigned long long)fs.f_bavail * fs.f_frsize / 1048576u));
    }
    long total, avail;
    meminfo(&total, &avail);
    add("mtotal", "%ld", total / 1024);
    add("mfree", "%ld", avail / 1024);
    int models = 0;
    long long bytes = 0;
    DIR *d = nam_dir ? opendir(nam_dir) : 0;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            size_t l = strlen(e->d_name);
            if (l > 4 && !strcmp(e->d_name + l - 4, ".nam")) {
                char path[512];
                struct stat st;
                snprintf(path, sizeof path, "%s/%s", nam_dir, e->d_name);
                models++;
                if (!stat(path, &st))
                    bytes += st.st_size;
            }
        }
        closedir(d);
    }
    add("nam", "%d", models);
    add("nammb", "%lld", bytes / 1048576);

    struct utsname u;
    struct sysinfo si;
    add("ver", "%s", WAVEOD_VERSION);
#ifdef WAVEOD_A64
    add("motor", "vfx-arm64");
#else
    add("motor", "vfx-gp150");
#endif
    add("build", "%s %s", __DATE__, __TIME__);
    if (!uname(&u)) {
        add("kernel", "%s %s", u.release, u.machine);
        add("host", "%s", u.nodename);
    }
    if (!sysinfo(&si))
        add("up", "%ld", si.uptime);
    char temp[16];
    readline("/sys/class/thermal/thermal_zone0/temp", temp, sizeof temp);
    if (temp[0])
        add("temp", "%.1f", atof(temp) / 1000.0);
}

/* ---- the requests ---- */

static const struct { const char *key, *conf; } kept[] = {
    { "ingain", "INGAIN" }, { "outgain", "GANHO" }, { "av", "AVVOL" }, { "mic", "MICVOL" }, { "pcm", "PCMVOL" } };

static float clamp(float v, float hi) { return v < 0.0f ? 0.0f : v > hi ? hi : v; }

/* "chans" IN:OUT_L,OUT_R, each 1 to 16 (the panel's ÁUDIO screen, any channels): "7:5,6" -> "7 5,6" for waveboxctl chans.
   Only digits get through to the shell line. */
static int chans_arg(const char *value, char *arg, size_t size)
{
    int in, left, right;
    char extra;
    if (sscanf(value, "%d:%d,%d%c", &in, &left, &right, &extra) != 3)
        return 0;
    if (in < 1 || in > 16 || left < 1 || left > 16 || right < 1 || right > 16)
        return 0;
    snprintf(arg, size, "%d %d,%d", in, left, right);
    return 1;
}

/* the "waveboxctl" command applies it and restarts this program (see choose_card) */
static void choose_chans(const char *value)
{
    char arg[24], line[96];
    if (!chans_arg(value, arg, sizeof arg))
        return;
    snprintf(line, sizeof line, "setsid ./waveboxctl chans %s >/dev/null 2>&1 </dev/null &", arg);
    if (system(line) < 0)
        perror("settings: waveod");
}

static void set(const char *key, const char *value)
{
    float in, outg, v = (float)atof(value);
    audio_gains(&in, &outg);
    if (!strcmp(key, "card"))
        choose_card(value);
    else if (!strcmp(key, "chans"))
        choose_chans(value);
    else if (!strcmp(key, "restart") && !strcmp(value, "box"))
        restart_box();
    else if (!strcmp(key, "ingain"))
        audio_set_gains(clamp(v, 4.0f), outg);
    else if (!strcmp(key, "outgain"))
        audio_set_gains(in, clamp(v, 3.0f));
    else if (!strcmp(key, "av"))
        volume(AV_CARD, AV_MIXER, 0, (int)clamp(v, 100.0f));
    else if (!strcmp(key, "mic"))
        volume(MOMIX, "Mic", 1, (int)clamp(v, 100.0f));
    else if (!strcmp(key, "pcm"))
        volume(MOMIX, "PCM", 0, (int)clamp(v, 100.0f));
    else if (!strcmp(key, "avmode"))
        choose_av(value);
    else if (!strcmp(key, "hwin"))
        card_volume(1, (int)clamp(v, 100.0f));
    else if (!strcmp(key, "hwout"))
        card_volume(0, (int)clamp(v, 100.0f));
}

static void save(void)
{
    float in, outg;
    char value[16];
    audio_gains(&in, &outg);
    for (unsigned i = 0; i < sizeof kept / sizeof *kept; i++) {
        const char *key = kept[i].key;
        int pct = !strcmp(key, "av") ? volume(AV_CARD, AV_MIXER, 0, -1)
                  : !strcmp(key, "mic") ? volume(MOMIX, "Mic", 1, -1)
                  : !strcmp(key, "pcm") ? volume(MOMIX, "PCM", 0, -1) : 0;
        if (!strcmp(key, "ingain"))
            snprintf(value, sizeof value, "%.2f", (double)in);
        else if (!strcmp(key, "outgain"))
            snprintf(value, sizeof value, "%.2f", (double)outg);
        else if (pct >= 0)
            snprintf(value, sizeof value, "%d%%", pct);
        else
            continue;                                   /* no such card now: what was kept stays */
        conf_set(kept[i].conf, value);
    }
}

/* "#wifi join HEXSSID HEXPASS": the panel (ESP32) scanned and asked for the network; the box joins it with wpa_cli.
   HEXPASS "-" = an open network. Hex, so that no letter can break the line; the commands run without a shell.
   Answer: "!wifi|ok=1" or "!wifi|ok=0|err=why". */
static int unhex(const char *h, char *to, size_t size)
{
    size_t n, len = strlen(h);
    if (len % 2 || len / 2 >= size)
        return -1;
    for (n = 0; n < len / 2; n++) {
        unsigned v;
        if (sscanf(h + 2 * n, "%2x", &v) != 1)
            return -1;
        to[n] = (char)v;
    }
    to[n] = 0;
    return (int)n;
}

/* runs argv (no shell); the first line it prints goes to out; 0 = it exited with 0 */
static int run(char *const argv[], char *out, size_t out_size)
{
    int p[2];
    char buf[128] = "";
    int status = 0;
    ssize_t got;
    if (pipe(p))
        return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return -1;
    }
    if (!pid) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(p[1]);
    got = read(p[0], buf, sizeof buf - 1);
    close(p[0]);
    waitpid(pid, &status, 0);
    buf[got > 0 ? got : 0] = 0;
    buf[strcspn(buf, "\r\n")] = 0;
    if (out)
        snprintf(out, out_size, "%s", buf);
    return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : -1;
}

static int wpa(const char *iface, const char *a, const char *b, const char *c, const char *d, char *out, size_t out_size)
{
    char *argv[9] = { "wpa_cli", "-i", (char *)iface, (char *)a, (char *)b, (char *)c, (char *)d, 0, 0 };
    return run(argv, out, out_size);
}

static int wifi_line(const char *line, char *reply, int size)
{
    char sub[8] = "", hs[80] = "", hp[160] = "", ssid[40], pass[72] = "", name[16], shown[64], id[16] = "", psk[80];
    int dbm, bad;
    sscanf(line + 5, " %7s %79s %159s", sub, hs, hp);
    if (strcmp(sub, "join"))
        return 0;
    if (unhex(hs, ssid, sizeof ssid) < 1 || (strcmp(hp, "-") && unhex(hp, pass, sizeof pass) < 0))
        return snprintf(reply, (size_t)size, "!wifi|ok=0|err=pedido invalido\n");
    if (!has_wifi())
        return snprintf(reply, (size_t)size, "!wifi|ok=0|err=box sem driver de Wi-Fi\n");
    if (strchr(pass, '"') || strchr(pass, '\\'))
        return snprintf(reply, (size_t)size, "!wifi|ok=0|err=senha com aspas nao serve\n");
    wifi(name, sizeof name, shown, sizeof shown, &dbm);
    snprintf(psk, sizeof psk, "\"%s\"", pass);
    if (wpa(name, "add_network", 0, 0, 0, id, sizeof id) || id[0] < '0' || id[0] > '9')
        return snprintf(reply, (size_t)size, "!wifi|ok=0|err=wpa_supplicant parado\n");
    bad = wpa(name, "set_network", id, "ssid", hs, 0, 0);        /* no quotes: wpa_cli reads it as hex */
    bad |= pass[0] ? wpa(name, "set_network", id, "psk", psk, 0, 0) : wpa(name, "set_network", id, "key_mgmt", "NONE", 0, 0);
    bad |= wpa(name, "enable_network", id, 0, 0, 0, 0);
    bad |= wpa(name, "select_network", id, 0, 0, 0, 0);
    if (!bad)
        (void)wpa(name, "save_config", 0, 0, 0, 0, 0);
    return snprintf(reply, (size_t)size, bad ? "!wifi|ok=0|err=a box recusou a rede\n" : "!wifi|ok=1\n");
}

/* "#vnc on|off|get": the browser shown to the panel over VNC (tools/wavebox/vnc). Answer: "!vnc|run=0|1|port=5900|ips=A,B" -
   run is 1 when the VNC port answers; ips are the addresses of the box the panel can try */
static int vnc_line(const char *line, char *reply, int size)
{
    char cmd[8] = "", ips[96] = "";
    sscanf(line + 4, " %7s", cmd);
    if (!strcmp(cmd, "on"))
        (void)system("systemctl start --no-block wavebox-vnc");
    else if (!strcmp(cmd, "off"))
        (void)system("systemctl stop --no-block wavebox-vnc");
    else if (strcmp(cmd, "get"))
        return 0;
    int run = 0, s = socket(AF_INET, SOCK_STREAM, 0);
    if (s >= 0) {
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(5900), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
        run = !connect(s, (struct sockaddr *)&a, sizeof a);
        close(s);
    }
    struct ifaddrs *all, *i;
    if (!getifaddrs(&all)) {
        for (i = all; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !(i->ifa_flags & IFF_LOOPBACK) && (i->ifa_flags & IFF_UP)) {
                char ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr, ip, sizeof ip);
                if (strlen(ips) + strlen(ip) + 2 < sizeof ips)
                    strcat(strcat(ips, ips[0] ? "," : ""), ip);
            }
        freeifaddrs(all);
    }
    return snprintf(reply, (size_t)size, "!vnc|run=%d|port=5900|ips=%s\n", run, ips);
}

int settings_line(const char *line, char *reply, int size)
{
    char cmd[16] = "", key[16] = "", value[32] = "";
    if (!strncmp(line, "#wifi", 5))
        return wifi_line(line, reply, size);
    if (!strncmp(line, "#vnc", 4))
        return vnc_line(line, reply, size);
    if (strncmp(line, "#cfg", 4))
        return 0;
    sscanf(line + 4, " %15s %15s %31s", cmd, key, value);
    if (!strcmp(cmd, "set") && key[0] && value[0])
        set(key, value);
    else if (!strcmp(cmd, "save"))
        save();
    else if (strcmp(cmd, "get"))
        return 0;
    out = reply;
    out_size = size - 2;
    out_n = snprintf(reply, (size_t)size, "!cfg");
    report();
    out_n += snprintf(reply + out_n, (size_t)(size - out_n), "\n");
    return out_n;
}
