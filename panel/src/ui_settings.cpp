#include "ui_settings.h"

#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_parts.h"
#include "ui_vnc.h"

#ifndef PANEL_VERSION
#define PANEL_VERSION "dev"
#endif

static constexpr int TABS = 4, SLIDERS = 5, ASK_MS = 1500, LOST_MS = 4500, HOLD_MS = 1800, SEND_MS = 80;
static const char *const TAB_NAME[TABS] = {"ÁUDIO", "REDE", "DISCO", "SOBRE"};

// Os ajustes de áudio: a chave que o waveod conhece, o alcance do controle e como aparece.
static const struct {
  const char *label, *key;
  int max, per;       // o controle vai de 0 a max; o valor é o do controle / per
  bool percent;       // volume em %, senão ganho
} SLIDER[SLIDERS] = {
    {"GANHO DE ENTRADA", "ingain", 80, 20, false},
    {"GANHO DE SAÍDA", "outgain", 60, 20, false},
    {"VOLUME SAÍDA AV", "av", 100, 1, true},
    {"VOLUME MIC MOMIX", "mic", 100, 1, true},
    {"VOLUME SAÍDA MOMIX", "pcm", 100, 1, true},
};

static struct {
  lv_obj_t *page, *sub, *tab[TABS], *tabText[TABS], *body[TABS], *card;
  lv_obj_t *slider[SLIDERS], *value[SLIDERS], *name[SLIDERS];
  lv_obj_t *wifi[4], *cable[3], *about[9];
  lv_obj_t *diskBar, *diskFill, *diskText, *ramBar, *ramFill, *ramText, *namText;
} ui;

static constexpr size_t INFO = 1536;
static char *info;                                   // na memória do LVGL (PSRAM): a RAM interna está no limite
static uint32_t now, heard, asked, held[SLIDERS], sentAt[SLIDERS];
static int tab;

// ---- A resposta do waveod ---------------------------------------------------

static bool field(const char *key, char *out, size_t size) {
  char find[24];
  snprintf(find, sizeof find, "|%s=", key);
  out[0] = 0;
  const char *at = info ? strstr(info, find) : nullptr;
  if (!info || !at) return false;
  at += strlen(find);
  size_t n = strcspn(at, "|\n");
  if (n >= size) n = size - 1;
  memcpy(out, at, n);
  out[n] = 0;
  return true;
}

static long number(const char *key, long none = -1) {
  char text[24];
  return field(key, text, sizeof text) && text[0] ? atol(text) : none;
}

static float real(const char *key) {
  char text[24];
  return field(key, text, sizeof text) ? (float)atof(text) : 0.0f;
}

void settingsLine(const char *line) {
  if (strncmp(line, "!cfg|", 5)) return;
  if (info) strlcpy(info, line, INFO);
  heard = now ? now : 1;
}

// ---- Peças ------------------------------------------------------------------

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w, int hi, lv_event_cb_t cb, int arg) {
  lv_obj_t *s = lv_slider_create(parent);
  lv_obj_remove_style_all(s);
  lv_obj_set_pos(s, x, y);
  lv_obj_set_size(s, w, 8);
  lv_obj_set_ext_click_area(s, 14);
  lv_slider_set_range(s, 0, hi);
  for (int part : {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB}) {
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, part);
    lv_obj_set_style_radius(s, part == LV_PART_KNOB ? LV_RADIUS_CIRCLE : 4, part);
    lv_obj_set_style_bg_color(s, rgb(part == LV_PART_MAIN ? C_TRACK : part == LV_PART_KNOB ? C_TEXT : C_ACC), part);
  }
  lv_obj_set_style_pad_all(s, 9, LV_PART_KNOB);
  lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)arg);
  lv_obj_add_event_cb(s, cb, LV_EVENT_RELEASED, (void *)(intptr_t)arg);
  return s;
}

// Uma linha "nome ... valor" de uma aba de texto.
static lv_obj_t *line(lv_obj_t *parent, int y, const char *name) {
  at(parent, 10, y + 2, &gp_bold_13, C_LABEL, name);
  lv_obj_t *v = at(parent, 140, y, &gp_text_15, C_TEXT);
  lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
  lv_obj_set_width(v, 330);
  return v;
}

static lv_obj_t *meter(lv_obj_t *parent, int y, lv_obj_t **fill) {
  lv_obj_t *track = rect(parent, 10, y, 460, 12, C_TRACK);
  lv_obj_set_style_radius(track, 4, 0);
  *fill = rect(track, 0, 0, 1, 12, C_ACC);
  lv_obj_set_style_radius(*fill, 4, 0);
  return track;
}

static void meterSet(lv_obj_t *fill, lv_obj_t *text, long used, long total, const char *unit) {
  char t[64];
  if (total <= 0) {
    setText(text, "sem resposta");
    lv_obj_set_width(fill, 1);
    return;
  }
  const int percent = (int)(used * 100 / total);
  lv_obj_set_width(fill, LV_MAX(1, percent * 460 / 100));
  setBg(fill, percent > 90 ? C_CLIP : C_ACC);
  if (total >= 1024) snprintf(t, sizeof t, "%.1f de %.1f G%s usados (%d%%),  %.1f G%s livres", used / 1024.0, total / 1024.0, unit, percent,
                              (total - used) / 1024.0, unit);
  else snprintf(t, sizeof t, "%ld de %ld M%s usados (%d%%),  %ld M%s livres", used, total, unit, percent, total - used, unit);
  setText(text, t);
}

// ---- Atualizar --------------------------------------------------------------

static void refresh() {
  char text[200], a[64], b[64];
  const bool alive = heard && (int32_t)(now - heard) < LOST_MS;
  if (alive) {
    field("ver", a, sizeof a);
    snprintf(text, sizeof text, "waveOD %s", a);
  } else {
    snprintf(text, sizeof text, "sem resposta da box");
  }
  setText(ui.sub, text);
  setColor(ui.sub, alive ? C_GOOD : C_CLIP);

  // áudio
  for (int i = 0; i < SLIDERS; i++) {
    const float v = i < 2 ? real(SLIDER[i].key) : (float)number(SLIDER[i].key);
    const bool have = alive && (i < 2 ? field(SLIDER[i].key, a, sizeof a) : v >= 0);
    show(ui.slider[i], have);
    setColor(ui.name[i], have ? C_TEXT : C_OFF);
    if (!have) {
      setText(ui.value[i], alive ? "sem placa" : "-");
      setColor(ui.value[i], C_OFF);
      continue;
    }
    if (!lv_obj_has_state(ui.slider[i], LV_STATE_PRESSED) && (int32_t)(held[i] - now) <= 0)
      lv_slider_set_value(ui.slider[i], (int)(v * SLIDER[i].per + 0.5f), LV_ANIM_OFF);
    const int shown = lv_slider_get_value(ui.slider[i]);
    if (SLIDER[i].percent) snprintf(text, sizeof text, "%d%%", shown);
    else snprintf(text, sizeof text, "%.2f", (double)shown / SLIDER[i].per);
    setText(ui.value[i], text);
    setColor(ui.value[i], C_TEXT);
  }
  field("card", a, sizeof a);
  field("outcard", b, sizeof b);
  snprintf(text, sizeof text, "Entrada %s    Saída %s    %s", a[0] ? a : "-", b[0] ? b : "-",
           number("cardup", 0) ? "placa ligada" : "placa ausente");
  setText(ui.card, alive ? text : "");
  setColor(ui.card, number("cardup", 0) ? C_LABEL : C_CLIP);

  // rede
  field("wssid", a, sizeof a);
  setText(ui.wifi[0], !alive ? "-" : number("wlink", 0) ? (a[0] ? a : "conectado") : "desconectado");
  const long dbm = number("wdbm", 0);
  if (dbm) snprintf(text, sizeof text, "%ld dBm  (%s)", dbm, dbm >= -55 ? "ótimo" : dbm >= -67 ? "bom" : dbm >= -75 ? "regular" : "fraco");
  else snprintf(text, sizeof text, "-");
  setText(ui.wifi[1], text);
  field("wip", a, sizeof a);
  setText(ui.wifi[2], a[0] ? a : "-");
  field("wmac", a, sizeof a);
  setText(ui.wifi[3], a[0] ? a : "-");
  setText(ui.cable[0], !alive ? "-" : number("elink", 0) ? "conectado" : "sem cabo");
  field("eip", a, sizeof a);
  setText(ui.cable[1], a[0] ? a : "-");
  field("emac", a, sizeof a);
  setText(ui.cable[2], a[0] ? a : "-");

  // disco, memória, modelos
  const long dtotal = number("dtotal", 0), dfree = number("dfree", 0);
  meterSet(ui.diskFill, ui.diskText, dtotal - dfree, dtotal, "B");
  const long mtotal = number("mtotal", 0), mfree = number("mfree", 0);
  meterSet(ui.ramFill, ui.ramText, mtotal - mfree, mtotal, "B");
  snprintf(text, sizeof text, "%ld arquivos .nam,  %ld MB", number("nam", 0), number("nammb", 0));
  setText(ui.namText, alive ? text : "-");

  // sobre
  field("ver", a, sizeof a);
  field("motor", b, sizeof b);
  snprintf(text, sizeof text, "%s   (motor %s)", a[0] ? a : "-", b);
  setText(ui.about[0], text);
  field("build", a, sizeof a);
  setText(ui.about[1], a[0] ? a : "-");
  snprintf(text, sizeof text, "%s   (%s %s)", PANEL_VERSION, __DATE__, __TIME__);
  setText(ui.about[2], text);
  field("kernel", a, sizeof a);
  setText(ui.about[3], a[0] ? a : "-");
  field("host", a, sizeof a);
  setText(ui.about[4], a[0] ? a : "-");
  const long up = number("up", -1);
  if (up < 0) snprintf(text, sizeof text, "-");
  else if (up >= 86400) snprintf(text, sizeof text, "%ld d %ld h %ld min", up / 86400, up / 3600 % 24, up / 60 % 60);
  else snprintf(text, sizeof text, "%ld:%02ld:%02ld", up / 3600, up / 60 % 60, up % 60);
  setText(ui.about[5], text);
  field("temp", a, sizeof a);
  snprintf(text, sizeof text, a[0] ? "%s C" : "-", a);
  setText(ui.about[6], text);
  field("card", a, sizeof a);
  setText(ui.about[7], a[0] ? a : "-");
  field("outcard", a, sizeof a);
  setText(ui.about[8], a[0] ? a : "-");
}

static void tabShow(int n) {
  tab = n;
  for (int i = 0; i < TABS; i++) {
    show(ui.body[i], i == n);
    setBorder(ui.tab[i], i == n ? C_ACC : C_BORDER);
    setColor(ui.tabText[i], i == n ? C_ACC : C_LABEL);
  }
}

static void ask() {
  asked = now;
  settingsSend("get");
}

static void onSlide(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  const bool done = lv_event_get_code(e) == LV_EVENT_RELEASED;
  const int v = lv_slider_get_value(ui.slider[i]);
  char text[48];
  held[i] = now + HOLD_MS;
  if (done || (int32_t)(now - sentAt[i]) >= SEND_MS) {          // arrastando: de vez em quando; ao soltar: o valor final
    sentAt[i] = now;
    if (SLIDER[i].percent) snprintf(text, sizeof text, "set %s %d", SLIDER[i].key, v);
    else snprintf(text, sizeof text, "set %s %.2f", SLIDER[i].key, (double)v / SLIDER[i].per);
    settingsSend(text);
  }
  if (done) settingsSend("save");
  refresh();
}

// ---- Criar ------------------------------------------------------------------

void settingsCreate() {
  info = (char *)lv_malloc(INFO);
  if (info) memset(info, 0, INFO);
  ui.page = layer();
  lv_obj_t *b = button(ui.page, 4, 2, 64, 40, [](lv_event_t *) { show(ui.page, false); });
  chevron(b, 6, false);
  at(ui.page, 80, 4, &gp_value_20, C_TEXT, "Ajustes");
  ui.sub = at(ui.page, 80, 27, &gp_bold_13, C_LABEL);
  rect(ui.page, 0, 46, W, 1, C_LINE);
  for (int i = 0; i < TABS; i++) {
    ui.tab[i] = button(ui.page, 4 + i * 119, 52, 115, 30, [](lv_event_t *e) {
      tabShow((int)(intptr_t)lv_event_get_user_data(e));
      refresh();
    }, i);
    ui.tabText[i] = in(ui.tab[i], &gp_bold_13, C_LABEL, TAB_NAME[i]);
    ui.body[i] = box(ui.page, 0, 90, W, H - 90);
  }

  for (int i = 0; i < SLIDERS; i++) {
    const int y = 6 + i * 40;
    ui.name[i] = at(ui.body[0], 10, y + 2, &gp_bold_13, C_TEXT, SLIDER[i].label);
    ui.slider[i] = bar(ui.body[0], 172, y + 6, 208, SLIDER[i].max, onSlide, i);
    ui.value[i] = at(ui.body[0], 400, y, &gp_bold_16, C_TEXT);
  }
  ui.card = at(ui.body[0], 10, 210, &gp_bold_13, C_LABEL);

  static const char *const WIFI[] = {"Rede", "Sinal", "IP", "MAC"}, *const CABLE[] = {"Estado", "IP", "MAC"};
  at(ui.body[1], 10, 2, &gp_bold_13, C_ACC, "WI-FI");
  for (int i = 0; i < 4; i++) ui.wifi[i] = line(ui.body[1], 24 + i * 22, WIFI[i]);
  at(ui.body[1], 10, 120, &gp_bold_13, C_ACC, "CABO");
  for (int i = 0; i < 3; i++) ui.cable[i] = line(ui.body[1], 142 + i * 22, CABLE[i]);

  lv_obj_t *vnc = button(ui.body[1], 10, 202, 224, 26, [](lv_event_t *) { vncScreenOpen(); });
  in(vnc, &gp_bold_13, C_LABEL, "NAVEGADOR DA BOX (VNC)");

  at(ui.body[2], 10, 6, &gp_bold_13, C_ACC, "ARMAZENAMENTO (/)");
  ui.diskBar = meter(ui.body[2], 28, &ui.diskFill);
  ui.diskText = at(ui.body[2], 10, 46, &gp_text_15, C_TEXT);
  at(ui.body[2], 10, 84, &gp_bold_13, C_ACC, "MEMÓRIA RAM");
  ui.ramBar = meter(ui.body[2], 106, &ui.ramFill);
  ui.ramText = at(ui.body[2], 10, 124, &gp_text_15, C_TEXT);
  at(ui.body[2], 10, 162, &gp_bold_13, C_ACC, "MODELOS NAM");
  ui.namText = at(ui.body[2], 10, 184, &gp_text_15, C_TEXT);

  static const char *const ABOUT[] = {"waveOD", "Compilado", "Painel", "Kernel", "Host", "Ligada há", "Temperatura", "Placa entrada", "Placa saída"};
  for (int i = 0; i < 9; i++) ui.about[i] = line(ui.body[3], 2 + i * 24, ABOUT[i]);

  tabShow(0);
}

void settingsOpen() {
  tabShow(0);
  heard = 0;
  if (info) info[0] = 0;
  for (uint32_t &h : held) h = 0;
  show(ui.page, true);
  ask();
  refresh();
}

void settingsShow(uint32_t nowMs) {
  now = nowMs;
  if (!visible(ui.page)) return;
  if (nowMs - asked >= ASK_MS) ask();
  static uint32_t drawn;
  if (nowMs - drawn >= 250) {
    drawn = nowMs;
    refresh();
  }
}
