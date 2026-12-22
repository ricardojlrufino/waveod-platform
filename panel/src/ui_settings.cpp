#include "ui_settings.h"

#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_parts.h"
#include "net.h"
#include "ui_shop.h"
#include "ui_vnc.h"
#include "ui_log.h"

#ifndef PANEL_VERSION
#define PANEL_VERSION "dev"
#endif

static constexpr int TABS = 4, SLIDERS = 5, MODES = 2, ASK_MS = 1500, LOST_MS = 4500, CLIP_MS = 4000, HOLD_MS = 1800, SEND_MS = 80,
                     TOP = 47, METER_W = W - 24;           // onde começa a aba; a largura das barras de disco e RAM
static const char *const TAB_NAME[TABS] = {"ÁUDIO", "REDE", "DISCO", "SOBRE"};

// A placa de áudio: o valor que o waveod conhece e o que aparece no botão.
static const struct { const char *key, *label; } MODE[MODES] = {
    {"auto", "AUTO"}, {"gp150", "GP-150"}};

// Os ajustes de áudio: a chave que o waveod conhece, o alcance do controle e como aparece.
static const struct {
  const char *label, *key;
  int max, per;       // o controle vai de 0 a max; o valor é o do controle / per
  bool percent;       // volume em %, senão ganho
} SLIDER[SLIDERS] = {
    {"GANHO DE ENTRADA", "ingain", 80, 20, false},
    {"GANHO DE SAÍDA", "outgain", 60, 20, false},
    {"VOLUME SAÍDA AV", "av", 100, 1, true},
    // o mixer da placa em uso (só aparecem com a placa que tem esse controle)
    {"CAPTURA (ENTRADA)", "hwin", 100, 1, true},
    {"MASTER (SAÍDA)", "hwout", 100, 1, true},
};

static struct {
  lv_obj_t *page, *lost, *level[2], *rate, *tab[TABS], *tabText[TABS], *body[TABS], *card;
  lv_obj_t *mode[MODES], *act[2];
  lv_obj_t *chanSel[3];                                // entrada, saída L, saída R: dropdowns de 1 a 16 (na janela)
  lv_obj_t *chanPop;                                   // a janela CANAIS, aberta por CONFIGURAR
  lv_obj_t *avBox[2], *avMark[2], *avText[2];                      // saída AV e saída pela placa: checkboxes (AV = também, só AV, só placa)
  lv_obj_t *slider[SLIDERS], *value[SLIDERS], *name[SLIDERS];
  lv_obj_t *wifi[4], *cable[2], *netAct[3], *panelNet[3], *about[9];
  lv_obj_t *diskFill, *diskText, *ramFill, *ramText, *namText;
} ui;

static constexpr size_t INFO = 1536;
static char *info;                                   // na memória do LVGL (PSRAM): a RAM interna está no limite
static uint32_t now, opened, heard, asked, held, sentAt;            // só um controle é arrastado por vez: o último tocado
static int heldI = -1;
// Canais da placa (entrada, saída L, saída R), de 1 a 16. Cada toque no − ou no + só muda o que aparece; o envio
// sai depois de um tempo sem toques, porque cada envio reinicia o waveod.
static constexpr uint32_t CHAN_SEND_MS = 900;
static int chanEdit[3] = {7, 5, 6};
static bool chanEditing;
static uint32_t chanAt;
static int tab;
static uint32_t armedAt;                              // o toque que pede confirmação (reiniciar): quando, e qual
static int armed = -1;
static constexpr int CONFIRM_MS = 3000;
static const char *const ACT_LABEL[2] = {"REINICIAR PAINEL", "REINICIAR WAVEBOX"};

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

bool settingsBoxWifi(char *ssid, size_t size) {
  char ip[20];
  return field("wssid", ssid, size) && ssid[0] && number("wlink", 0) && field("wip", ip, sizeof ip) && ip[0];
}

// ---- Peças ------------------------------------------------------------------

static lv_obj_t *bar(lv_obj_t *parent, int x, int y, int w, int hi, lv_event_cb_t cb, int arg) {
  lv_obj_t *s = lv_slider_create(parent);
  lv_obj_remove_style_all(s);
  lv_obj_set_pos(s, x, y);
  lv_obj_set_size(s, w, 8);
  lv_obj_set_ext_click_area(s, 12);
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

// Um checkbox: o quadrado, a marca e o nome, sem moldura de botão; a área de toque é toda a largura w.
static void check(lv_obj_t *parent, int x, int y, int w, const char *name, lv_event_cb_t cb, int arg, lv_obj_t **square,
                  lv_obj_t **mark, lv_obj_t **text) {
  static const lv_point_precise_t TICK[3] = {{0, 5}, {4, 9}, {12, 0}};
  lv_obj_t *o = box(parent, x, y, w, 34);
  onTap(o, cb, arg);
  *square = frame(o, 0, 6, 22, 22, C_LABEL, 4);
  *mark = lv_line_create(*square);
  lv_line_set_points(*mark, TICK, 3);
  lv_obj_set_style_line_width(*mark, 3, 0);
  lv_obj_set_style_line_rounded(*mark, true, 0);
  lv_obj_set_style_line_color(*mark, rgb(C_BG), 0);
  lv_obj_center(*mark);
  *text = at(o, 30, 9, &gp_bold_13, C_LABEL, name);
}

// Uma linha "nome ... valor" de uma aba de texto.
static lv_obj_t *line(lv_obj_t *parent, int x, int y, int nameW, int valueW, const char *name) {
  at(parent, x, y + 2, &gp_bold_13, C_LABEL, name);
  lv_obj_t *v = at(parent, x + nameW, y, &gp_text_15, C_TEXT);
  lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
  lv_obj_set_size(v, valueW, 20);                 // uma linha: o que não cabe vira "..."
  return v;
}

static lv_obj_t *meter(lv_obj_t *parent, int y, lv_obj_t **fill) {
  lv_obj_t *track = rect(parent, 12, y, METER_W, 12, C_TRACK);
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
  lv_obj_set_width(fill, LV_MAX(1, percent * METER_W / 100));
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
  show(ui.lost, !alive && now - opened > ASK_MS);   // a versão fica na aba SOBRE; aqui só o que está errado

  // áudio. As linhas do mixer da placa (captura e master) só aparecem se a placa em uso tem o controle
  for (int i = 0; i < SLIDERS; i++) {
    const bool mixer = i >= 3;
    const float v = i < 2 ? real(SLIDER[i].key) : (float)number(SLIDER[i].key);
    const bool have = alive && (i < 2 ? field(SLIDER[i].key, a, sizeof a) : v >= 0);
    show(ui.slider[i], have);
    show(ui.name[i], have || !mixer);
    show(ui.value[i], have || !mixer);
    setColor(ui.name[i], have ? C_TEXT : C_OFF);
    if (!have) {
      if (mixer) continue;                        // a placa não tem o controle: a linha some
      setText(ui.value[i], alive ? "sem placa" : "-");
      setColor(ui.value[i], C_OFF);
      continue;
    }
    if (!lv_obj_has_state(ui.slider[i], LV_STATE_PRESSED) && (heldI != i || (int32_t)(held - now) <= 0))
      lv_slider_set_value(ui.slider[i], (int)(v * SLIDER[i].per + 0.5f), LV_ANIM_OFF);
    const int shown = lv_slider_get_value(ui.slider[i]);
    if (SLIDER[i].percent) snprintf(text, sizeof text, "%d%%", shown);
    else snprintf(text, sizeof text, "%.2f", (double)shown / SLIDER[i].per);
    setText(ui.value[i], text);
    setColor(ui.value[i], C_TEXT);
  }
  field("mode", a, sizeof a);
  for (int i = 0; i < MODES; i++) {
    const bool on = alive && !strcmp(a, MODE[i].key);
    setBorder(ui.mode[i], on ? C_ACC : C_BORDER);
    setColor(lv_obj_get_child(ui.mode[i], 0), on ? C_ACC : alive ? C_LABEL : C_OFF);
  }
  if (alive && !chanEditing) {                       // os canais que o waveod usa (wavebox.conf)
    chanEdit[0] = (int)number("in", chanEdit[0]);
    if (field("out", a, sizeof a)) sscanf(a, "%d,%d", &chanEdit[1], &chanEdit[2]);
  }
  for (int i = 0; i < 3; i++) {
    if (!lv_dropdown_is_open(ui.chanSel[i])) lv_dropdown_set_selected(ui.chanSel[i], chanEdit[i] - 1);
    if (alive) lv_obj_remove_state(ui.chanSel[i], LV_STATE_DISABLED);
    else lv_obj_add_state(ui.chanSel[i], LV_STATE_DISABLED);
  }
  field("card", a, sizeof a);
  field("outcard", b, sizeof b);
  // a placa a 44,1 kHz (a Pocket Master) é convertida pela box: o alerta fica em vermelho, na linha da placa
  const int rate = number("cardrate", 0);
  const bool connecting = number("plugging", 0) != 0;   // waveboxctl plug: a placa está sendo conectada
  if (connecting)
    snprintf(text, sizeof text, "AUDIO CONNECTING... (~10S)");
  else
    snprintf(text, sizeof text, "%s", number("cardup", 0) ? "placa ligada" : "placa ausente");
  setText(ui.card, alive ? text : "");
  setColor(ui.card, connecting ? C_ACC : number("cardup", 0) ? C_LABEL : C_CLIP);
  show(ui.rate, alive && number("cardup", 0) && rate && rate != 48000);
  // os níveis (dB abaixo do máximo) tomam o lugar do "placa ligada"; o CLIP fica uns segundos
  static const char *const LEVEL[2][2] = {{"lin", "ENT"}, {"lout", "SAÍ"}};
  static uint32_t clipAt[2];
  const bool levels = alive && !connecting && number("cardup", 0) && field("lin", b, sizeof b);
  show(ui.card, !levels);
  for (int k = 0; k < 2; k++) {
    show(ui.level[k], levels);
    if (!levels) { clipAt[k] = 0; continue; }
    field(LEVEL[k][0], b, sizeof b);
    if (!strcmp(b, "clip")) clipAt[k] = now | 1;
    const bool clip = clipAt[k] && now - clipAt[k] < CLIP_MS;
    if (clip) snprintf(text, sizeof text, "%s CLIP", LEVEL[k][1]);
    else snprintf(text, sizeof text, "%s %s dB", LEVEL[k][1], b);
    setText(ui.level[k], text);
    setColor(ui.level[k], clip ? C_CLIP : atoi(b) > -3 ? C_TEXT : C_LABEL);
  }
  // saída AV e saída pela placa: "also" = as duas, "only" = só AV, "off" = só placa
  field("avmode", a, sizeof a);
  const bool avOn = alive && strcmp(a, "off") != 0, cardOn = alive && strcmp(a, "only") != 0;
  for (int k = 0; k < 2; k++) {
    const bool on = k == 0 ? avOn : cardOn;
    setBorder(ui.avBox[k], on ? C_ACC : alive ? C_LABEL : C_BORDER);
    setBg(ui.avBox[k], on ? C_ACC : C_BG);
    show(ui.avMark[k], on);
    setColor(ui.avText[k], on ? C_TEXT : alive ? C_LABEL : C_OFF);
  }

  // rede
  field("wssid", a, sizeof a);
  const bool noWifi = alive && !number("whw", 1);     // a box sem placa de Wi-Fi: o kernel dela não tem o driver
  setText(ui.wifi[0], !alive ? "-" : noWifi ? "sem driver de Wi-Fi" : number("wlink", 0) && a[0] ? a : "desconectada");
  setColor(ui.wifi[0], !alive ? C_TEXT : !noWifi && number("wlink", 0) && a[0] ? C_GOOD : C_CLIP);
  setText(ui.netAct[0], noWifi ? "BOX SEM WI-FI" : "CONECTAR A BOX");
  setColor(ui.netAct[0], noWifi ? C_OFF : C_TEXT);
  const long dbm = number("wdbm", 0);
  if (dbm) snprintf(text, sizeof text, "%ld dBm  (%s)", dbm, dbm >= -55 ? "ótimo" : dbm >= -67 ? "bom" : dbm >= -75 ? "regular" : "fraco");
  else snprintf(text, sizeof text, "-");
  setText(ui.wifi[1], text);
  field("wip", a, sizeof a);
  setText(ui.wifi[2], a[0] ? a : "-");
  field("wmac", a, sizeof a);
  setText(ui.wifi[3], a[0] ? a : "-");
  field("eip", a, sizeof a);                       // com IP está conectado: sem ele, o texto toma o lugar do IP
  setText(ui.cable[0], a[0] ? a : alive ? "desconectado" : "-");
  setColor(ui.cable[0], a[0] || !alive ? C_TEXT : C_CLIP);
  field("emac", a, sizeof a);
  setText(ui.cable[1], a[0] ? a : "-");

  {                                                // o Wi-Fi do próprio painel (ESP32): só liga enquanto há o que buscar
    char ps[33], pip[16];
    int prssi;
    const bool up = netLink(ps, &prssi, pip);
    const char *saved = netSaved();
    const int checked = netChecked();
    setText(ui.panelNet[0], up ? ps : saved[0] ? saved : "nenhuma");
    setColor(ui.panelNet[0], up ? C_GOOD : saved[0] ? C_TEXT : C_CLIP);
    setText(ui.panelNet[1], up ? pip : "-");
    if (up) snprintf(text, sizeof text, "%d dBm", prssi);
    else snprintf(text, sizeof text, "%s", !saved[0] ? "-" : netKeeps() ? (checked < 0 ? "não conectou" : "conectando...")
                       : checked < 0 ? "não conectou" : checked ? "desligado, rede ok" : "desligado");
    setText(ui.panelNet[2], text);
    setColor(ui.panelNet[2], !up && saved[0] && checked < 0 ? C_CLIP : C_TEXT);
  }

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
  if (armed >= 0 && now - armedAt > CONFIRM_MS) armed = -1;
  for (int i = 0; i < 2; i++) {
    setText(lv_obj_get_child(ui.act[i], 0), armed == i ? "TOQUE DE NOVO" : ACT_LABEL[i]);
    setColor(lv_obj_get_child(ui.act[i], 0), armed == i ? C_CLIP : C_TEXT);
    setBorder(ui.act[i], armed == i ? C_CLIP : C_BORDER);
  }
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
  held = now + HOLD_MS;
  heldI = i;
  if (done || (int32_t)(now - sentAt) >= SEND_MS) {          // arrastando: de vez em quando; ao soltar: o valor final
    sentAt = now;
    if (SLIDER[i].percent) snprintf(text, sizeof text, "set %s %d", SLIDER[i].key, v);
    else snprintf(text, sizeof text, "set %s %.2f", SLIDER[i].key, (double)v / SLIDER[i].per);
    settingsSend(text);
  }
  if (done) settingsSend("save");
  refresh();
}

static void onMode(lv_event_t *e) {
  char text[32];
  snprintf(text, sizeof text, "set card %s", MODE[(int)(intptr_t)lv_event_get_user_data(e)].key);
  settingsSend(text);
  heard = 0;                                   // o waveod reinicia: some a resposta até ele voltar
  if (info) info[0] = 0;
  refresh();
}

// Os canais são dropdowns (select) de 1 a 16, no tema escuro da tela.
static const char CHAN_OPTIONS[] = "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15\n16";

static lv_obj_t *dropdown(lv_obj_t *parent, int x, int y, int w, lv_event_cb_t cb, int arg) {
  lv_obj_t *d = lv_dropdown_create(parent);
  lv_dropdown_set_options(d, CHAN_OPTIONS);
  lv_dropdown_set_symbol(d, "v");
  lv_obj_set_pos(d, x, y);
  lv_obj_set_size(d, w, 26);
  lv_obj_set_style_bg_color(d, rgb(C_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(d, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(d, rgb(C_BORDER), LV_PART_MAIN);
  lv_obj_set_style_border_width(d, 1, LV_PART_MAIN);
  lv_obj_set_style_radius(d, 5, LV_PART_MAIN);
  lv_obj_set_style_text_font(d, &gp_bold_13, LV_PART_MAIN);
  lv_obj_set_style_text_color(d, rgb(C_TEXT), LV_PART_MAIN);
  lv_obj_set_style_pad_left(d, 6, LV_PART_MAIN);
  lv_obj_set_style_pad_top(d, 3, LV_PART_MAIN);
  lv_obj_set_style_text_color(d, rgb(C_ACC), LV_PART_INDICATOR);
  lv_obj_t *list = lv_dropdown_get_list(d);
  lv_obj_set_style_bg_color(list, rgb(C_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(list, rgb(C_BORDER), LV_PART_MAIN);
  lv_obj_set_style_text_font(list, &gp_bold_13, LV_PART_MAIN);
  lv_obj_set_style_text_color(list, rgb(C_TEXT), LV_PART_MAIN);
  lv_obj_set_style_pad_top(list, 2, LV_PART_MAIN);
  lv_obj_set_style_pad_bottom(list, 2, LV_PART_MAIN);
  lv_obj_set_style_max_height(list, 150, LV_PART_MAIN);
  lv_obj_set_style_bg_color(list, rgb(C_ACC), LV_PART_SELECTED);
  lv_obj_set_style_text_color(list, rgb(C_BG), LV_PART_SELECTED);
  lv_obj_add_event_cb(d, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)arg);
  return d;
}

// A escolha de um dropdown (arg = 0 entrada, 1 saída L, 2 saída R): livre, de 1 a 16.
static void onChan(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  chanEdit[i] = (int)lv_dropdown_get_selected(ui.chanSel[i]) + 1;
  chanEditing = true;
  chanAt = now;
  refresh();
}

// Checkboxes de saída (arg 0 = AV, 1 = placa): muda um e manda o modo que resulta. Pelo menos uma saída fica ligada.
static void onAvOut(lv_event_t *e) {
  const int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (!(heard && (int32_t)(now - heard) < LOST_MS)) return;
  char a[16];
  field("avmode", a, sizeof a);
  bool av = strcmp(a, "off") != 0, card = strcmp(a, "only") != 0;
  if (k == 0) av = !av;
  else card = !card;
  if (!av && !card) return;
  char text[32];
  snprintf(text, sizeof text, "set avmode %s", av && card ? "also" : av ? "only" : "off");
  settingsSend(text);
  heard = 0;                                   // o waveod reinicia: some a resposta até ele voltar
  if (info) info[0] = 0;
  refresh();
}

// Reiniciar: o primeiro toque pede confirmação por 3 s; o segundo faz.
static void onAct(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (armed != i) {
    armed = i;
    armedAt = now;
    refresh();
    return;
  }
  armed = -1;
  if (i == 0) {
    settingsRestartPanel();
  } else {
    settingsSend("set restart box");
    heard = 0;
    if (info) info[0] = 0;
  }
  refresh();
}

// ---- Criar ------------------------------------------------------------------

void settingsCreate() {
  info = (char *)lv_malloc(INFO);
  if (info) memset(info, 0, INFO);
  ui.page = layer();
  // uma linha só: voltar e as abas; o resto da tela é da aba
  lv_obj_t *b = button(ui.page, 4, 4, 56, 38, [](lv_event_t *) { show(ui.page, false); });
  chevron(b, 6, false);
  for (int i = 0; i < TABS; i++) {
    ui.tab[i] = button(ui.page, 66 + i * 103, 4, 99, 38, [](lv_event_t *e) {
      tabShow((int)(intptr_t)lv_event_get_user_data(e));
      refresh();
    }, i);
    ui.tabText[i] = in(ui.tab[i], &gp_bold_13, C_LABEL, TAB_NAME[i]);
    ui.body[i] = box(ui.page, 0, TOP, W, H - TOP);
  }
  rect(ui.page, 0, TOP - 1, W, 1, C_LINE);
  ui.lost = at(ui.page, 0, H - 18, &gp_bold_13, C_CLIP, "SEM RESPOSTA DA BOX");
  lv_obj_set_width(ui.lost, W);
  lv_obj_set_style_text_align(ui.lost, LV_TEXT_ALIGN_CENTER, 0);
  show(ui.lost, false);

  // ÁUDIO: a placa e a saída em cima; os controles embaixo (os dois do mixer, no fim, somem com a placa que não os tem)
  lv_obj_t *p = ui.body[0];
  at(p, 12, 17, &gp_bold_13, C_LABEL, "PLACA");
  for (int i = 0; i < MODES; i++) {
    ui.mode[i] = button(p, 76 + i * 104, 8, 98, 34, onMode, i);
    in(ui.mode[i], &gp_bold_13, C_LABEL, MODE[i].label);
  }
  // CANAIS abre a janela da entrada e das saídas L e R, cada uma um dropdown de 1 a 16
  lv_obj_t *cfg = button(p, 370, 8, 98, 34, [](lv_event_t *) { show(ui.chanPop, true); }, 0);
  in(cfg, &gp_bold_13, C_TEXT, "CANAIS...");
  // saída: AV e placa, dois checkboxes; o status da placa fica à direita
  static const char *const AV_LABEL[2] = {"AV", "PLACA"};
  at(p, 12, 57, &gp_bold_13, C_LABEL, "SAÍDA");
  for (int k = 0; k < 2; k++) {
    check(p, 76 + k * 104, 48, 98, AV_LABEL[k], onAvOut, k, &ui.avBox[k], &ui.avMark[k], &ui.avText[k]);
  }
  ui.card = at(p, 284, 57, &gp_bold_13, C_LABEL);
  ui.rate = at(p, 296, 17, &gp_bold_13, C_CLIP, "44,1 kHz");
  show(ui.rate, false);
  for (int k = 0; k < 2; k++) ui.level[k] = at(p, 292 + k * 92, 57, &gp_bold_13, C_LABEL);
  rect(p, 12, 91, W - 24, 1, C_LINE);
  for (int i = 0; i < SLIDERS; i++) {
    const int y = 100 + i * 31;
    ui.name[i] = at(p, 12, y + 2, &gp_bold_13, C_TEXT, SLIDER[i].label);
    ui.slider[i] = bar(p, 184, y + 6, 214, SLIDER[i].max, onSlide, i);
    ui.value[i] = at(p, 416, y, &gp_bold_16, C_TEXT);
  }
  ui.chanPop = frame(ui.page, 60, 54, 360, 232);          // por cima da aba (é criada depois dela)
  lv_obj_add_flag(ui.chanPop, LV_OBJ_FLAG_CLICKABLE);     // os toques nela não passam para a aba
  show(ui.chanPop, false);
  at(ui.chanPop, 16, 12, &gp_bold_16, C_ACC, "CANAIS DA PLACA");
  static const char *const CHAN_LABEL[3] = {"ENTRADA", "SAÍDA L", "SAÍDA R"};
  for (int i = 0; i < 3; i++) {
    at(ui.chanPop, 16, 53 + i * 38, &gp_bold_13, C_LABEL, CHAN_LABEL[i]);
    ui.chanSel[i] = dropdown(ui.chanPop, 234, 47 + i * 38, 110, onChan, i);
  }
  at(ui.chanPop, 16, 160, &gp_bold_13, C_LABEL, "A mudança reinicia o áudio da box.");
  lv_obj_t *close = button(ui.chanPop, 228, 186, 116, 34, [](lv_event_t *) { show(ui.chanPop, false); }, 0);
  in(close, &gp_bold_13, C_TEXT, "FECHAR");

  // REDE: a box à esquerda, o painel à direita, as ações embaixo
  p = ui.body[1];
  static const char *const WIFI[] = {"Rede", "Sinal", "IP", "MAC"}, *const CABLE[] = {"IP", "MAC"};
  at(p, 12, 10, &gp_bold_13, C_ACC, "WI-FI DA BOX");
  for (int i = 0; i < 4; i++) ui.wifi[i] = line(p, 12, 32 + i * 23, 54, 180, WIFI[i]);
  at(p, 12, 136, &gp_bold_13, C_ACC, "CABO DA BOX");
  for (int i = 0; i < 2; i++) ui.cable[i] = line(p, 12, 158 + i * 23, 54, 180, CABLE[i]);
  rect(p, 256, 10, 1, 192, C_LINE);
  at(p, 270, 10, &gp_bold_13, C_ACC, "WI-FI DO PAINEL");
  static const char *const PNET[] = {"Rede", "IP", "Estado"};
  for (int i = 0; i < 3; i++) ui.panelNet[i] = line(p, 270, 32 + i * 23, 54, 146, PNET[i]);
  static const struct { const char *label; lv_event_cb_t go; } NET[3] = {
      {"CONECTAR A BOX", [](lv_event_t *) { if (number("whw", 1)) shopWifiBox(); }},
      {"CONECTAR O PAINEL", [](lv_event_t *) { shopWifi(); }},
      {"NAVEGADOR (VNC)", [](lv_event_t *) { vncScreenOpen(); }}};
  const int acts = VNC_ON ? 3 : 2, step = 462 / acts;
  for (int i = 0; i < acts; i++) ui.netAct[i] = in(button(p, 12 + i * step, 214, step - 6, 34, NET[i].go), &gp_bold_13, C_TEXT, NET[i].label);

  p = ui.body[2];
  at(p, 12, 12, &gp_bold_13, C_ACC, "ARMAZENAMENTO (/)");
  meter(p, 36, &ui.diskFill);
  ui.diskText = at(p, 12, 54, &gp_text_15, C_TEXT);
  at(p, 12, 98, &gp_bold_13, C_ACC, "MEMÓRIA RAM");
  meter(p, 122, &ui.ramFill);
  ui.ramText = at(p, 12, 140, &gp_text_15, C_TEXT);
  at(p, 12, 184, &gp_bold_13, C_ACC, "MODELOS NAM");
  ui.namText = at(p, 12, 206, &gp_text_15, C_TEXT);

  p = ui.body[3];
  static const char *const ABOUT[] = {"waveOD", "Compilado", "Painel", "Kernel", "Host", "Ligada há", "Temperatura", "Placa entrada", "Placa saída"};
  for (int i = 0; i < 9; i++) ui.about[i] = line(p, 12, 8 + i * 22, 130, 326, ABOUT[i]);
  for (int i = 0; i < 2; i++) {
    ui.act[i] = button(p, 166 + i * 154, 214, 148, 34, onAct, i);
    in(ui.act[i], &gp_bold_13, C_TEXT, ACT_LABEL[i]);
  }
  in(button(p, 12, 214, 148, 34, [](lv_event_t *) { logScreenOpen(); }), &gp_bold_13, C_TEXT, "LOG DA BOX");

  tabShow(0);
}

void settingsOpen() {
  armed = -1;
  opened = now;
  show(ui.chanPop, false);
  tabShow(0);
  heard = 0;
  if (info) info[0] = 0;
  held = 0;
  show(ui.page, true);
  ask();
  refresh();
}

void settingsShow(uint32_t nowMs) {
  now = nowMs;
  if (!visible(ui.page)) return;
  if (chanEditing && nowMs - chanAt >= CHAN_SEND_MS) {    // o último toque nos canais: um só envio, um só reinício
    chanEditing = false;
    char text[40];
    snprintf(text, sizeof text, "set chans %d:%d,%d", chanEdit[0], chanEdit[1], chanEdit[2]);
    settingsSend(text);
    heard = 0;                                   // o waveod reinicia: some a resposta até ele voltar
    if (info) info[0] = 0;
  }
  if (nowMs - asked >= ASK_MS) ask();
  static uint32_t drawn;
  if (nowMs - drawn >= 250) {
    drawn = nowMs;
    refresh();
  }
}
