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

static constexpr int TABS = 4, SLIDERS = 5, MODES = 2, ASK_MS = 1500, LOST_MS = 4500, HOLD_MS = 1800, SEND_MS = 80;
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
  lv_obj_t *page, *sub, *tab[TABS], *tabText[TABS], *body[TABS], *card;
  lv_obj_t *mode[MODES], *act[2];
  lv_obj_t *chanSel[3];                                // entrada, saída L, saída R: dropdowns de 1 a 16 (na janela)
  lv_obj_t *chanPop;                                   // a janela CANAIS, aberta por CONFIGURAR
  lv_obj_t *avBtn[2], *avText[2];                      // saída AV e saída pela placa: checkboxes (AV = também, só AV, só placa)
  lv_obj_t *slider[SLIDERS], *value[SLIDERS], *name[SLIDERS];
  lv_obj_t *wifi[4], *cable[2], *panelNet[3], *about[9];
  lv_obj_t *diskFill, *diskText, *ramFill, *ramText, *namText;
} ui;

static constexpr size_t INFO = 1536;
static char *info;                                   // na memória do LVGL (PSRAM): a RAM interna está no limite
static uint32_t now, heard, asked, held, sentAt;            // só um controle é arrastado por vez: o último tocado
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
  // a placa a 44,1 kHz (a Pocket Master) é convertida pela box: o alerta fica em vermelho, no lugar do status
  const int rate = number("cardrate", 0);
  const bool connecting = number("plugging", 0) != 0;   // waveboxctl plug: a placa está sendo conectada
  if (connecting)
    snprintf(text, sizeof text, "AUDIO CONNECTING... (~10S)");
  else if (number("cardup", 0) && rate && rate != 48000)
    snprintf(text, sizeof text, "ATENÇÃO 44,1 kHz");
  else
    snprintf(text, sizeof text, "%s", number("cardup", 0) ? "placa ligada" : "placa ausente");
  setText(ui.card, alive ? text : "");
  setColor(ui.card, connecting ? C_ACC : number("cardup", 0) && rate == 48000 ? C_LABEL : C_CLIP);
  // saída AV e saída pela placa: "also" = as duas, "only" = só AV, "off" = só placa
  field("avmode", a, sizeof a);
  const bool avOn = alive && strcmp(a, "off") != 0, cardOn = alive && strcmp(a, "only") != 0;
  for (int k = 0; k < 2; k++) {
    const bool on = k == 0 ? avOn : cardOn;
    setBorder(ui.avBtn[k], on ? C_ACC : C_BORDER);
    setColor(ui.avText[k], on ? C_ACC : alive ? C_LABEL : C_OFF);
  }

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
    setText(ui.panelNet[0], up ? ps : saved[0] ? "desconectado" : "sem rede guardada");
    setColor(ui.panelNet[0], up ? C_GOOD : C_CLIP);
    setText(ui.panelNet[1], up ? pip : "-");
    if (up) snprintf(text, sizeof text, "%d dBm", prssi);
    else snprintf(text, sizeof text, "%s", saved[0] ? saved : "-");
    setText(ui.panelNet[2], text);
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
    setColor(lv_obj_get_child(ui.act[i], 0), armed == i ? C_CLIP : C_LABEL);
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
    const int y = 6 + i * 26;
    ui.name[i] = at(ui.body[0], 16, y + 2, &gp_bold_13, C_TEXT, SLIDER[i].label);
    ui.slider[i] = bar(ui.body[0], 184, y + 6, 196, SLIDER[i].max, onSlide, i);
    ui.value[i] = at(ui.body[0], 408, y, &gp_bold_16, C_TEXT);
  }
  at(ui.body[0], 10, 146, &gp_bold_13, C_TEXT, "PLACA");
  for (int i = 0; i < MODES; i++) {
    ui.mode[i] = button(ui.body[0], 70 + i * 100, 140, 96, 28, onMode, i);
    in(ui.mode[i], &gp_bold_13, C_LABEL, MODE[i].label);
  }
  // CONFIGURAR abre a janela dos canais (entrada, saída L, saída R; cada uma um dropdown de 1 a 16)
  lv_obj_t *cfg = button(ui.body[0], 290, 140, 110, 28, [](lv_event_t *) { show(ui.chanPop, true); }, 0);
  in(cfg, &gp_bold_13, C_LABEL, "CONFIGURAR");
  ui.chanPop = frame(ui.page, 40, 36, 400, 248);          // por cima da aba (é criada depois dela)
  show(ui.chanPop, false);
  at(ui.chanPop, 16, 14, &gp_bold_16, C_ACC, "CANAIS DA PLACA");
  static const char *const CHAN_LABEL[3] = {"ENTRADA", "SAÍDA L", "SAÍDA R"};
  for (int i = 0; i < 3; i++) {
    at(ui.chanPop, 16, 72 + i * 40, &gp_bold_13, C_LABEL, CHAN_LABEL[i]);
    ui.chanSel[i] = dropdown(ui.chanPop, 170, 66 + i * 40, 110, onChan, i);
  }
  at(ui.chanPop, 16, 196, &gp_bold_13, C_LABEL, "A mudança reinicia o áudio da box.");
  lv_obj_t *close = button(ui.chanPop, 268, 196, 116, 32, [](lv_event_t *) { show(ui.chanPop, false); }, 0);
  in(close, &gp_bold_13, C_TEXT, "FECHAR");
  // saída: AV e placa, dois checkboxes (botões que ficam marcados); o status da placa fica à direita
  static const char *const AV_LABEL[2] = {"SAÍDA AV", "SAÍDA PLACA"};
  static const int AV_X[2] = {10, 122}, AV_W[2] = {104, 118};
  for (int k = 0; k < 2; k++) {
    ui.avBtn[k] = button(ui.body[0], AV_X[k], 190, AV_W[k], 24, onAvOut, k);
    ui.avText[k] = in(ui.avBtn[k], &gp_bold_13, C_LABEL, AV_LABEL[k]);
  }
  ui.card = at(ui.body[0], 260, 196, &gp_bold_13, C_LABEL);

  static const char *const WIFI[] = {"Rede", "Sinal", "IP", "MAC"}, *const CABLE[] = {"IP", "MAC"};
  at(ui.body[1], 10, 2, &gp_bold_13, C_ACC, "WI-FI");
  for (int i = 0; i < 4; i++) ui.wifi[i] = line(ui.body[1], 24 + i * 22, WIFI[i]);
  lv_obj_t *boxWifi = button(ui.body[1], 300, 0, 170, 22, [](lv_event_t *) { shopWifiBox(); });
  in(boxWifi, &gp_bold_13, C_LABEL, "CONECTAR WI-FI DA BOX");
  at(ui.body[1], 10, 120, &gp_bold_13, C_ACC, "CABO");
  for (int i = 0; i < 2; i++) ui.cable[i] = line(ui.body[1], 142 + i * 22, CABLE[i]);

  at(ui.body[1], 300, 120, &gp_bold_13, C_ACC, "PAINEL (ESP32)");
  static const char *const PNET[] = {"Wi-Fi", "IP", "Sinal"};
  for (int i = 0; i < 3; i++) {
    at(ui.body[1], 300, 144 + i * 22, &gp_bold_13, C_LABEL, PNET[i]);
    ui.panelNet[i] = at(ui.body[1], 350, 142 + i * 22, &gp_text_15, C_TEXT);
    lv_label_set_long_mode(ui.panelNet[i], LV_LABEL_LONG_DOT);
    lv_obj_set_width(ui.panelNet[i], 120);
  }

  lv_obj_t *espWifi = button(ui.body[1], 300, 190, 170, 26, [](lv_event_t *) { shopWifi(); });
  in(espWifi, &gp_bold_13, C_LABEL, "CONECTAR WI-FI");

  lv_obj_t *vnc = button(ui.body[1], 10, 202, 224, 26, [](lv_event_t *) { vncScreenOpen(); });
  in(vnc, &gp_bold_13, C_LABEL, "NAVEGADOR DA BOX (VNC)");

  at(ui.body[2], 10, 6, &gp_bold_13, C_ACC, "ARMAZENAMENTO (/)");
  meter(ui.body[2], 28, &ui.diskFill);
  ui.diskText = at(ui.body[2], 10, 46, &gp_text_15, C_TEXT);
  at(ui.body[2], 10, 84, &gp_bold_13, C_ACC, "MEMÓRIA RAM");
  meter(ui.body[2], 106, &ui.ramFill);
  ui.ramText = at(ui.body[2], 10, 124, &gp_text_15, C_TEXT);
  at(ui.body[2], 10, 162, &gp_bold_13, C_ACC, "MODELOS NAM");
  ui.namText = at(ui.body[2], 10, 184, &gp_text_15, C_TEXT);

  static const char *const ABOUT[] = {"waveOD", "Compilado", "Painel", "Kernel", "Host", "Ligada há", "Temperatura", "Placa entrada", "Placa saída"};
  for (int i = 0; i < 9; i++) ui.about[i] = line(ui.body[3], 0 + i * 20, ABOUT[i]);
  lv_obj_t *dmesg = button(ui.body[3], 300, 0, 170, 26, [](lv_event_t *) { logScreenOpen(); });
  in(dmesg, &gp_bold_13, C_LABEL, "LOG DA BOX (DMESG)");

  for (int i = 0; i < 2; i++) {
    ui.act[i] = button(ui.body[3], 10 + i * 236, 190, 224, 32, onAct, i);
    in(ui.act[i], &gp_bold_13, C_LABEL, ACT_LABEL[i]);
  }

  tabShow(0);
}

void settingsOpen() {
  armed = -1;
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
