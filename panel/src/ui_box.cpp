#include <initializer_list>
#include <math.h>
#include <stdio.h>

#include "box.h"
#include "ui_box.h"
#include "ui_parts.h"
#include "ui_shop.h"

static constexpr uint32_t HOLD_MS = 2500;       // o que se acabou de mexer não volta ao valor antigo da box

struct Column {
  lv_obj_t *title, *mute, *muteText, *model, *modelText, *size, *sizeText, *ir, *irText, *byp, *bypText, *pan, *panText, *level,
      *levelText;
};

static struct {
  lv_obj_t *page, *status, *power, *powerText, *mute, *muteText, *stats, *gain, *gainText, *apply, *applyText, *wifi;
  lv_obj_t *audio, *audioText;                  // botão ÁUDIO da tela da box
  lv_obj_t *io, *ioSend, *ioSendText, *ioIface, *ioIfaceText, *ioCard, *ioCardText, *ioVal[3], *ioApply, *ioApplyText;
  Column col[2];
} ui;

static BoxView view;
static BoxAmp edit[2];                          // modelo, IR e tamanho ainda não aplicados
static bool editing;
static BoxIo ioEdit;                            // áudio USB ainda não aplicado (tela ÁUDIO)
static uint32_t shown = ~0u, now, held[9];

static void refresh();
static void ioCreate();
static void ioOpen();

static lv_obj_t *slider(lv_obj_t *parent, int x, int y, int w, int lo, int hi, lv_event_cb_t cb, int arg) {
  lv_obj_t *s = lv_slider_create(parent);
  lv_obj_remove_style_all(s);
  lv_obj_set_pos(s, x, y);
  lv_obj_set_size(s, w, 8);
  lv_obj_set_ext_click_area(s, 12);
  lv_slider_set_range(s, lo, hi);
  for (int part : {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB}) {
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, part);
    lv_obj_set_style_radius(s, part == LV_PART_KNOB ? LV_RADIUS_CIRCLE : 4, part);
    lv_obj_set_style_bg_color(s, rgb(part == LV_PART_MAIN ? C_TRACK : part == LV_PART_KNOB ? C_TEXT : C_ACC), part);
  }
  lv_obj_set_style_pad_all(s, 8, LV_PART_KNOB);
  lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)arg);
  return s;
}

static void onPan(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  view.amp[c].pan = lv_slider_get_value(ui.col[c].pan) / 20.0f;
  held[c] = now + HOLD_MS;
  boxSet("pan", c, view.amp[c].pan);
  refresh();
}

static void onLevel(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  view.amp[c].level = lv_slider_get_value(ui.col[c].level) / 2.0f;
  held[2 + c] = now + HOLD_MS;
  boxSet("level", c, view.amp[c].level);
  refresh();
}

static void onGain(lv_event_t *) {
  view.gain = lv_slider_get_value(ui.gain) / 100.0f;
  held[4] = now + HOLD_MS;
  boxSet("gain", -1, view.gain);
  refresh();
}

static void onMute(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  view.amp[c].mute = !view.amp[c].mute;
  held[5 + c] = now + HOLD_MS;
  boxSet("amute", c, view.amp[c].mute);
  refresh();
}

static void onBypass(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  view.amp[c].irbyp = !view.amp[c].irbyp;
  held[7 + c] = now + HOLD_MS;
  boxSet("irbyp", c, view.amp[c].irbyp);
  refresh();
}

static void startEdit() {
  if (editing) return;
  edit[0] = view.amp[0];
  edit[1] = view.amp[1];
  editing = true;
}

static void onModel(lv_event_t *e) {             // toque: o próximo da lista; no amp B, também "sem amp B"
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  if (!view.nmodels) return;
  startEdit();
  if (++edit[c].model >= view.nmodels) edit[c].model = c ? -1 : 0;
  refresh();
}

static void onIr(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  startEdit();
  if (++edit[c].ir >= view.nirs) edit[c].ir = -1;
  refresh();
}

static void onSize(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  startEdit();
  edit[c].full = !edit[c].full;
  refresh();
}

static lv_obj_t *textButton(lv_obj_t *parent, int x, int y, int w, int h, lv_obj_t **text, lv_event_cb_t cb, int arg) {
  lv_obj_t *b = button(parent, x, y, w, h, cb, arg);
  *text = in(b, &gp_bold_13, C_TEXT);
  lv_label_set_long_mode(*text, LV_LABEL_LONG_DOT);
  return b;
}

static void columnCreate(int c) {
  Column &k = ui.col[c];
  const int x = c * 240;
  k.title = at(ui.page, x + 10, 82, &gp_bold_16, C_LABEL, c ? "AMP B" : "AMP A");
  k.mute = textButton(ui.page, x + 160, 74, 72, 32, &k.muteText, onMute, c);
  k.model = textButton(ui.page, x + 8, 112, 164, 34, &k.modelText, onModel, c);
  k.size = textButton(ui.page, x + 176, 112, 56, 34, &k.sizeText, onSize, c);
  k.ir = textButton(ui.page, x + 8, 150, 164, 34, &k.irText, onIr, c);
  k.byp = textButton(ui.page, x + 176, 150, 56, 34, &k.bypText, onBypass, c);
  at(ui.page, x + 10, 198, &gp_bold_13, C_LABEL, "PAN");
  k.pan = slider(ui.page, x + 58, 202, 112, -20, 20, onPan, c);
  k.panText = at(ui.page, x + 184, 198, &gp_bold_13, C_TEXT);
  at(ui.page, x + 10, 234, &gp_bold_13, C_LABEL, "NÍVEL");
  k.level = slider(ui.page, x + 58, 238, 112, -48, 24, onLevel, c);
  k.levelText = at(ui.page, x + 184, 234, &gp_bold_13, C_TEXT);
}

void boxCreate() {
  ui.page = layer();
  lv_obj_t *b = frame(ui.page, 4, 2, 64, 40);
  lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
  onTap(b, [](lv_event_t *) {
    boxClose();
    show(ui.page, false);
  });
  chevron(b, 6, false);
  at(ui.page, 80, 4, &gp_value_20, C_TEXT, "wavebox");
  ui.status = at(ui.page, 80, 27, &gp_bold_13, C_LABEL);
  ui.mute = textButton(ui.page, 302, 2, 80, 40, &ui.muteText, [](lv_event_t *) { boxSet("mute", -1, !view.mute); }, 0);
  ui.power = textButton(ui.page, 388, 2, 88, 40, &ui.powerText, [](lv_event_t *) { boxPower(!view.active); }, 0);
  ui.audio = textButton(ui.page, 236, 2, 60, 40, &ui.audioText, [](lv_event_t *) { ioOpen(); }, 0);
  setText(ui.audioText, "ÁUDIO");
  rect(ui.page, 0, 46, W, 1, C_LINE);
  ui.stats = at(ui.page, 10, 53, &gp_bold_13, C_LABEL);
  rect(ui.page, 0, 70, W, 1, C_LINE);
  rect(ui.page, 240, 70, 1, 190, C_LINE);
  for (int c = 0; c < 2; c++) columnCreate(c);
  rect(ui.page, 0, 260, W, 1, C_LINE);
  at(ui.page, 10, 283, &gp_bold_13, C_LABEL, "SAÍDA");
  ui.gain = slider(ui.page, 68, 287, 200, 0, 100, onGain, 0);
  ui.gainText = at(ui.page, 286, 283, &gp_bold_13, C_TEXT);
  ui.apply = textButton(ui.page, 344, 268, 132, 44, &ui.applyText, [](lv_event_t *) {
    if (!editing) return;
    boxChain(edit);
    editing = false;
    view.playing = false;
    refresh();
  }, 0);
  setText(ui.applyText, "APLICAR");
  ui.wifi = textButton(ui.page, 344, 268, 132, 44, &b, [](lv_event_t *) {
    boxClose();
    show(ui.page, false);
    shopWifi();
  }, 0);
  setText(b, "WI-FI");
  ioCreate();
}

static void toggled(lv_obj_t *b, lv_obj_t *text, bool on, uint32_t color, const char *label) {
  setText(text, label);
  setBg(b, on ? color : C_BG);
  setBorder(b, on ? color : C_BORDER);
  setColor(text, on ? C_BG : C_TEXT);
}

// ---- tela ÁUDIO: modo, placa e canais USB. Canais livres; trocar de modo só sugere os valores do servidor ----
static void refreshIo() {
  toggled(ui.ioSend, ui.ioSendText, !ioEdit.iface, C_ACC, "SEND/RETURN GP-150");
  toggled(ui.ioIface, ui.ioIfaceText, ioEdit.iface, C_ACC, "INTERFACE");
  setText(ui.ioCardText, ioEdit.card);
  const int v[3] = {ioEdit.in, ioEdit.out[0], ioEdit.out[1]};
  for (int r = 0; r < 3; r++) {
    char text[8];
    snprintf(text, sizeof text, "%d", v[r]);
    setText(ui.ioVal[r], text);
  }
}

static void ioMode(bool iface) {                // sugestão de placa e canais do modo (view.preset vem do servidor)
  ioEdit = view.preset[iface ? 1 : 0];
  refreshIo();
}

static void ioNextCard() {
  if (!view.ncards) return;
  int i = 0;
  while (i < view.ncards && strcmp(view.cards[i], ioEdit.card)) i++;
  strlcpy(ioEdit.card, view.cards[i < view.ncards ? (i + 1) % view.ncards : 0], sizeof ioEdit.card);
  refreshIo();
}

static void onChannel(lv_event_t *e) {          // arg = linha * 2 + (0 menos, 1 mais); linha 0 = entrada, 1 = saída L, 2 = saída R
  const int a = (int)(intptr_t)lv_event_get_user_data(e);
  int &v = a / 2 == 0 ? ioEdit.in : ioEdit.out[a / 2 - 1];
  v += a % 2 ? 1 : -1;
  if (v < 1) v = 1;
  if (v > 16) v = 16;
  refreshIo();
}

static void ioOpen() {
  ioEdit = view.io;                             // o que a box está usando agora
  show(ui.page, false);
  show(ui.io, true);
  refreshIo();
}

static void ioCreate() {
  ui.io = layer();
  lv_obj_t *b = frame(ui.io, 4, 2, 64, 40);
  lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
  onTap(b, [](lv_event_t *) {                   // voltar sem aplicar
    show(ui.io, false);
    show(ui.page, true);
    refresh();
  });
  chevron(b, 6, false);
  at(ui.io, 80, 4, &gp_value_20, C_TEXT, "Áudio USB");
  at(ui.io, 80, 27, &gp_bold_13, C_LABEL, "aplicar reinicia o áudio");
  rect(ui.io, 0, 46, W, 1, C_LINE);
  ui.ioSend = textButton(ui.io, 10, 60, 225, 44, &ui.ioSendText, [](lv_event_t *) { ioMode(false); }, 0);
  ui.ioIface = textButton(ui.io, 245, 60, 225, 44, &ui.ioIfaceText, [](lv_event_t *) { ioMode(true); }, 0);
  at(ui.io, 10, 130, &gp_bold_13, C_LABEL, "PLACA");
  ui.ioCard = textButton(ui.io, 90, 118, 380, 36, &ui.ioCardText, [](lv_event_t *) { ioNextCard(); }, 0);
  const char *rows[3] = {"ENTRADA", "SAÍDA L", "SAÍDA R"};
  for (int r = 0; r < 3; r++) {
    const int y = 170 + 44 * r;
    at(ui.io, 10, y + 12, &gp_bold_13, C_LABEL, rows[r]);
    lv_obj_t *minus = button(ui.io, 110, y, 56, 40, onChannel, 2 * r);
    in(minus, &gp_bold_16, C_TEXT, "-");
    ui.ioVal[r] = at(ui.io, 184, y + 12, &gp_bold_13, C_TEXT);
    lv_obj_t *plus = button(ui.io, 220, y, 56, 40, onChannel, 2 * r + 1);
    in(plus, &gp_bold_16, C_TEXT, "+");
  }
  ui.ioApply = textButton(ui.io, 344, 268, 132, 44, &ui.ioApplyText, [](lv_event_t *) {
    boxIo(ioEdit);
    show(ui.io, false);
    show(ui.page, true);
    refresh();
  }, 0);
  setText(ui.ioApplyText, "APLICAR");
  setBg(ui.ioApply, C_ACC);
  show(ui.io, false);
}

static void set(lv_obj_t *s, int value) {
  if (!lv_obj_has_state(s, LV_STATE_PRESSED)) lv_slider_set_value(s, value, LV_ANIM_OFF);
}

static void refresh() {
  char text[64];
  const bool on = view.link == BoxLink::On;
  if (view.error[0]) snprintf(text, sizeof text, "%s", view.error);
  else if (view.link == BoxLink::Wifi) snprintf(text, sizeof text, "Ligando o Wi-Fi...");
  else if (view.link == BoxLink::Search) snprintf(text, sizeof text, view.ssid[0] ? "Procurando na rede %s..." : "Procurando a box...", view.ssid);
  else snprintf(text, sizeof text, "%s  (%s)", view.playing ? "tocando" : view.active ? "carregando" : "parado", view.ssid);
  setText(ui.status, on || view.error[0] || view.link != BoxLink::On ? text : "");
  setColor(ui.status, view.error[0] ? C_CLIP : view.playing && on ? C_GOOD : C_LABEL);

  if (view.playing)
    snprintf(text, sizeof text, "CPU %d%%     XRUNS %d     RODANDO %d:%02d:%02d", view.cpu, view.xruns, view.uptime / 3600,
             view.uptime / 60 % 60, view.uptime % 60);
  else text[0] = 0;
  setText(ui.stats, text);

  show(ui.mute, on && view.playing);
  show(ui.power, on);
  show(ui.audio, on);
  show(ui.gain, on);
  toggled(ui.mute, ui.muteText, view.mute, C_CLIP, "MUDO");
  toggled(ui.power, ui.powerText, false, C_ACC, view.active ? "PARAR" : "INICIAR");
  set(ui.gain, (int)lroundf(view.gain * 100));
  snprintf(text, sizeof text, "%.2f", view.gain);
  setText(ui.gainText, on ? text : "");
  show(ui.apply, on && editing);
  setBg(ui.apply, C_ACC);
  show(ui.wifi, view.link == BoxLink::NoWifi);

  const BoxAmp *a = editing ? edit : view.amp;
  const bool dual = view.amp[1].model >= 0;
  for (int c = 0; c < 2; c++) {
    Column &k = ui.col[c];
    const bool amp = a[c].model >= 0, running = c == 0 || view.amp[c].model >= 0;
    for (lv_obj_t *o : {k.model, k.title}) show(o, on);
    for (lv_obj_t *o : {k.size, k.ir}) show(o, on && amp);
    for (lv_obj_t *o : {k.mute, k.byp, k.level, k.levelText}) show(o, on && amp && running);
    for (lv_obj_t *o : {k.pan, k.panText}) show(o, on && amp && running && dual);
    setText(k.modelText, amp ? view.models[a[c].model] : "sem amp B");
    setText(k.irText, a[c].ir >= 0 ? view.irs[a[c].ir] : "sem IR");
    setText(k.sizeText, a[c].full ? "FULL" : "LITE");
    setBorder(k.model, editing ? C_ACC : C_BORDER);
    toggled(k.mute, k.muteText, view.amp[c].mute, C_CLIP, "MUDO");
    toggled(k.byp, k.bypText, !view.amp[c].irbyp, C_GOOD, view.amp[c].irbyp ? "OFF" : "IR");
    const int pan = (int)lroundf(view.amp[c].pan * 100);
    set(k.pan, (int)lroundf(view.amp[c].pan * 20));
    if (pan) snprintf(text, sizeof text, "%s %d%%", pan < 0 ? "E" : "D", pan < 0 ? -pan : pan);
    else snprintf(text, sizeof text, "CENTRO");
    setText(k.panText, text);
    set(k.level, (int)lroundf(view.amp[c].level * 2));
    snprintf(text, sizeof text, "%+.1f dB", view.amp[c].level);
    setText(k.levelText, text);
  }
}

void boxScreenOpen() {
  editing = false;
  memset(&view, 0, sizeof view);
  view.link = BoxLink::Search;
  shown = ~0u;
  boxOpen();
  show(ui.page, true);
  refresh();
}

void boxScreenClose() {
  boxClose();
  show(ui.page, false);
  show(ui.io, false);
}

void boxScreenShow(uint32_t nowMs) {
  now = nowMs;
  if (!visible(ui.page) || shown == boxRevision()) return;
  shown = boxRevision();
  const BoxView old = view;
  boxRead(&view);
  for (int c = 0; c < 2; c++) {                  // o que se acabou de mexer fica como está aqui
    if ((int32_t)(held[c] - now) > 0) view.amp[c].pan = old.amp[c].pan;
    if ((int32_t)(held[2 + c] - now) > 0) view.amp[c].level = old.amp[c].level;
    if ((int32_t)(held[5 + c] - now) > 0) view.amp[c].mute = old.amp[c].mute;
    if ((int32_t)(held[7 + c] - now) > 0) view.amp[c].irbyp = old.amp[c].irbyp;
  }
  if ((int32_t)(held[4] - now) > 0) view.gain = old.gain;
  refresh();
}
