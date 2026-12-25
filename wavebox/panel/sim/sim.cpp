// A tela do ESP32 no PC, ligada ao firmware de verdade da GP-150 (gp_app.c, gp_presets.c, suite.c e bt_suite.c do
// waveod, com os efeitos do catálogo no lugar do áudio). Uso: sim PASTA < roteiro, um comando por linha:
//   tap X Y | hold X Y MS | drag X Y X2 Y2 | carry X Y X2 Y2 (toque longo, depois leva) | wait MS | shot NOME
//   on MENU 0|1 / knob MENU K V / preset N / remove MENU   mudanças feitas na pedaleira
//   lose P   perde P% dos pacotes | link 0|1 | state   o que a pedaleira e a tela têm
#include <lvgl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../src/net.h"
#include "../src/pedal.h"
#include "../src/ui.h"
#include "../src/ui_settings.h"
#include "../src/ui_log.h"
#include "../src/ui_shop.h"
extern "C" {
#include "board/gp150/bt_link.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#include "host/host.h"
void bt_suite_poll(struct bt_link *link);
int suite_restart(void);
void sim_restart(void);
}
#define W 480
#define H 320
static uint16_t panel[W * H];
alignas(4) static uint16_t drawBuf[W * 32];
static uint32_t now;
static lv_point_t finger;
static bool down;
static int up = 1, lose;
static uint32_t backAt;                       // reiniciando, até esta hora
static uint8_t to[64][PEDAL_PACKET], from[64][PEDAL_PACKET], last[PEDAL_PACKET];
static int toLen[64], fromLen[64], toN, fromN;

extern "C" uint32_t time_ms(void) { return now; }
// A box que responde aos ajustes: os mesmos campos que o waveod manda (src/platform/linux/settings.c).
static float cfgIn = 1.0f, cfgOut = 0.5f;
static int cfgAv = 80, cfgMic = 95, cfgPcm = -1;
static int cfgInCh = 7, cfgOutL = 5, cfgOutR = 6;
static int cfgHwIn = -1, cfgHwOut = -1;
static int cfgRate = 48000;                         // a taxa da placa: 44100 = a Pocket Master, convertida
static char cfgAvMode[16] = "also";                          // a saída: also (AV e placa), only (AV), off (placa)               // o mixer da placa em uso: -1 = a placa não tem      // os canais da placa (wavebox.conf IN, OUT)
static bool cfgMute;                                // box 0: a box não responde aos ajustes
void logSend(const char *command) { printf("log da box: %s\n", command); }
static char cfgLin[8] = "-12", cfgLout[8] = "-9";   // "level ENT SAI": os níveis em dB, ou clip
static bool cfgNoWifi;                              // "boxwifi 0": a box sem driver de Wi-Fi
static char cfgSsid[33];                            // a rede da box; "Aberta" entra, as outras não
void netSimSaved(bool right);
void netSimKeep(bool on);
void wifiSend(const char *command) {
  printf("wifi da box: %s\n", command);
  if (!strncmp(command, "join 416265727461", 17)) strcpy(cfgSsid, "Aberta");
  shopWifiLine("!wifi|ok=1");
}
void settingsRestartPanel() { printf("ajuste: reinicia o painel\n"); }
void settingsSend(const char *command) {
  char key[16], line[1536];
  float v;
  int ci, cl, cr;
  char am[16];
  if (cfgMute) return;
  if (sscanf(command, "set avmode %15s", am) == 1) {
    printf("ajuste: %s\n", command);
    strcpy(cfgAvMode, am);
    return;
  }
  if (sscanf(command, "set chans %d:%d,%d", &ci, &cl, &cr) == 3) {
    printf("ajuste: %s\n", command);
    cfgInCh = ci; cfgOutL = cl; cfgOutR = cr;
  } else if (sscanf(command, "set %15s %f", key, &v) == 2) {
    printf("ajuste: %s\n", command);
    if (!strcmp(key, "ingain")) cfgIn = v;
    else if (!strcmp(key, "outgain")) cfgOut = v;
    else if (!strcmp(key, "av")) cfgAv = (int)v;
    else if (!strcmp(key, "mic")) cfgMic = (int)v;
    else if (!strcmp(key, "pcm") && cfgPcm >= 0) cfgPcm = (int)v;
    else if (!strcmp(key, "hwin") && cfgHwIn >= 0) cfgHwIn = (int)v;
    else if (!strcmp(key, "hwout") && cfgHwOut >= 0) cfgHwOut = (int)v;
  } else if (!strcmp(command, "save")) {
    printf("ajuste: salvo\n");
  }
  snprintf(line, sizeof line,
           "!cfg|ingain=%.2f|outgain=%.2f|av=%d|mic=%d|pcm=%d|mode=gp150|card=GP150|outcard=GP150|in=%d|out=%d,%d|hwin=%d|hwout=%d|avmode=%s|cardup=1|lin=%s|lout=%s|cardrate=%d|whw=%d|wssid=%s|wdbm=%d|"
           "wip=%s|wmac=00:01:12:25:c9:f2|wlink=%d|eip=|emac=3c:e5:b4:24:16:fb|elink=0|dtotal=14500|dfree=9320|mtotal=1900|"
           "mfree=1250|nam=3|nammb=21|ver=0.5.0|motor=vfx-arm64|build=Dec 17 2026 23:34:14|kernel=6.18.55-meson64 aarch64|host=wavebox|"
           "up=2754|temp=61.9\n", (double)cfgIn, (double)cfgOut, cfgAv, cfgMic, cfgPcm, cfgInCh, cfgOutL, cfgOutR, cfgHwIn, cfgHwOut, cfgAvMode, cfgLin, cfgLout, cfgRate,
           !cfgNoWifi, cfgSsid, cfgSsid[0] ? -58 : 0, cfgSsid[0] ? "192.168.0.45" : "", cfgSsid[0] != 0);
  settingsLine(line);
}
static bool lost() { return rand() % 100 < lose; }
extern "C" {
int bt_link_ble_up(const struct bt_link *) { return up; }
int bt_link_can_say(const struct bt_link *) { return fromN < 2; }
int bt_link_packet(struct bt_link *, const uint8_t **p) {
  if (!toN) return 0;
  const int n = toLen[0];
  memcpy(last, to[0], n);
  memmove(to, to + 1, sizeof to[0] * --toN);
  memmove(toLen, toLen + 1, sizeof toLen[0] * toN);
  *p = last;
  return n;
}
void bt_link_say(struct bt_link *, const uint8_t *p, int n) {
  // um aviso curto perdido só aparece no aviso seguinte; no rádio de verdade isso não acontece
  if ((n == 8 || n > 40) && lost()) return;
  memcpy(from[fromN], p, n);
  fromLen[fromN++] = n;
}
}
static int sendIt(const uint8_t *p, int n) {
  if (!up || toN == 64) return 0;
  if (lost()) return 1;
  memcpy(to[toN], p, n);
  toLen[toN++] = n;
  return 1;
}
static void run(int ms) {
  static struct bt_link link;
  for (int t = 0; t < ms; t += 5) {
    now += 5;
    if (backAt && now >= backAt) backAt = 0, up = 1;
    pedal_linked(up, now);
    if (now % 15 == 0) {                        // o tempo que um pacote leva no rádio
      if (fromN) {
        pedal_packet(from[0], fromLen[0]);
        memmove(from, from + 1, sizeof from[0] * --fromN);
        memmove(fromLen, fromLen + 1, sizeof fromLen[0] * fromN);
      }
      bt_suite_poll(&link);
      if (up && suite_restart() && !backAt) {     // ela demora uns 3 s, e a conexão cai
        sim_restart();
        gp_app_init();
        toN = fromN = up = 0;
        backAt = now + 3000;
      }
      gp_app_keys(0, 0, 0, 0, now);
    }
    pedal_poll(now, sendIt);
    netPoll();
    uiShow(up ? 0 : 1, now);
    lv_timer_handler();
  }
}
static void shot(const char *dir, const char *name) {
  static uint32_t x[W * H];
  char path[512];
  lv_refr_now(nullptr);
  for (int i = 0; i < W * H; i++) {
    const uint32_t v = panel[i];
    x[i] = (v >> 11) * 255 / 31 << 16 | (v >> 5 & 63) * 255 / 63 << 8 | (v & 31) * 255 / 31;
  }
  snprintf(path, sizeof path, "%s/%s.png", dir, name);
  png_write_xrgb(path, x, W, H);
}
static void move(int x, int y, int ms) {
  const lv_point_t a = finger;
  for (int i = 1; i <= 10; i++) {
    finger = {a.x + (x - a.x) * i / 10, a.y + (y - a.y) * i / 10};
    run(ms / 10);
  }
}
static int state(bool tell) {                            // compara a tela com a pedaleira
  struct gp_preset_view v;
  gp_app_playing(&v);
  int bad = pedal.preset != gp_state.preset || pedal.changed != (gp_state.changed != 0);
  if (tell) printf("preset %d changed %d cost %d order", (int)gp_state.preset + 1, (int)gp_state.changed, gp_app_cost());
  for (int i = 0; tell && i < 12; i++) printf(" %d%s", v.order[i], v.on[v.order[i]] ? "*" : "");
  for (int m = 0; m < 12; m++) {
    bad |= v.order[m] != pedal.order[m] || v.on[m] != pedal.on[m] || v.id[m] != pedal.id[m];
    for (int k = 0; k < 15; k++) bad |= v.knob[m][k] != pedal.knob[m][k];
  }
  if (tell) printf(" %s\n", bad ? "DIFERENTE" : "igual");
  return bad;
}
int main(int argc, char **argv) {
  const char *dir = argc > 1 ? argv[1] : ".";
  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return now; });
  lv_display_t *d = lv_display_create(W, H);
  lv_display_set_buffers(d, drawBuf, nullptr, sizeof drawBuf, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(d, [](lv_display_t *d, const lv_area_t *a, uint8_t *px) {
    const int w = lv_area_get_width(a);
    for (int y = a->y1; y <= a->y2; y++, px += 2 * w) memcpy(&panel[y * W + a->x1], px, 2 * w);
    lv_display_flush_ready(d);
  });
  lv_indev_t *in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, [](lv_indev_t *, lv_indev_data_t *data) {
    data->point = finger;
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  });
  sim_restart();
  gp_app_init();
  static char room[220 * 1024];
  pedal_memory(room, sizeof room);
  uiCreate();
  char line[128], name[64];
  int a, b, c, e, bad = 0;
  float f;
  while (fgets(line, sizeof line, stdin)) {
    const bool carry = sscanf(line, "carry %d %d %d %d", &a, &b, &c, &e) == 4;
    if (carry || sscanf(line, "drag %d %d %d %d", &a, &b, &c, &e) == 4) {
      finger = {a, b}; down = true; run(carry ? 600 : 50); move(c, e, 400); run(50);
      if (carry) shot(dir, "levando");
      down = false; run(100);
    } else if (sscanf(line, "tap %d %d", &a, &b) == 2) {
      finger = {a, b}; down = true; run(80); down = false; run(100);
    } else if (sscanf(line, "hold %d %d %d", &a, &b, &c) == 3) {
      finger = {a, b}; down = true; run(c); down = false; run(100);
    } else if (sscanf(line, "wait %d", &a) == 1) run(a);
    else if (sscanf(line, "shot %63s", name) == 1) shot(dir, name);
    else if (sscanf(line, "rate %d", &a) == 1) cfgRate = a;   // rate 44100: a placa a 44,1 kHz
    else if (sscanf(line, "mixer %d %d", &a, &b) == 2) cfgHwIn = a, cfgHwOut = b;   // a placa tem mixer (a, b em %); -1 -1 = não tem
    else if (!strncmp(line, "ajustes", 7)) settingsOpen();     // a tela de ajustes, como a engrenagem (só na build BOX=1)
    else if (sscanf(line, "boxwifi %d", &a) == 1) cfgNoWifi = !a;
    else if (sscanf(line, "level %7s %7s", cfgLin, cfgLout) == 2) ;
    else if (sscanf(line, "keep %d", &a) == 1) netSimKeep(a);
    else if (sscanf(line, "saved %d", &a) == 1) netSimSaved(a);   // a rede "Casa" guardada no painel, com a senha certa ou errada
    else if (sscanf(line, "box %d", &a) == 1) cfgMute = !a;    // box 0: sem resposta
    else if (sscanf(line, "lose %d", &a) == 1) lose = a;
    else if (sscanf(line, "xruns %d", &a) == 1) uiXruns(a);
    else if (sscanf(line, "cpu %d", &a) == 1) uiCpu(a);
    else if (sscanf(line, "sys %d %d", &a, &b) == 2) uiSys(a, b);
    else if (sscanf(line, "link %d", &a) == 1) up = a;
    else if (sscanf(line, "pcm %d", &a) == 1) cfgPcm = a;      // a Momix: -1 = sem placa
    else if (!strncmp(line, "usbloop", 7)) pedal.id[4] = 0x04ff0001, pedal.present[4] = 1, pedal.revision++;   // só a tela
    else if (sscanf(line, "on %d %d", &a, &b) == 2) gp_app_remote_on(a, b);
    else if (sscanf(line, "remove %d", &a) == 1) {
      for (int i = 0; i < GP_PLACES; i++) {
        const int k = gp_state.chain[i];
        if (k >= 0 && gp_fx_menu(k) == a) {
          gp_state.on[k] = 0;
          gp_state.chain[i] = -1;
          gp_fx_assign(k, -1);
          gp_state.changed = 1;
        }
      }
    } else if (sscanf(line, "preset %d", &a) == 1) gp_app_remote_preset(a - 1);
    else if (sscanf(line, "knob %d %d %f", &a, &b, &f) == 3) {
      struct gp_preset_view v;
      gp_app_playing(&v);
      gp_app_remote_knob(a, v.id[a], b, f);
    } else if (!strncmp(line, "state", 5)) {
      int t = 0;                                // com perdas, demora mais
      for (run(300); t < 20000 && (!pedal_synced() || state(false)); t += 100) run(100);
      printf("%2d.%d s  ", t / 1000, t / 100 % 10);
      bad += state(true);
    }
    else if (line[0] != '#' && line[0] != '\n') { fprintf(stderr, "? %s", line); return 2; }
  }
  printf("%s\n", bad ? "FALHOU" : "tudo igual nos dois lados");
  return bad != 0;
}
