#include "ui.h"

#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "boot_logo.h"
#include "net.h"
#include "pedal.h"
#include "ui_box.h"
#include "ui_log.h"
#include "ui_parts.h"
#include "ui_settings.h"
#include "ui_vnc.h"
#include "ui_shop.h"

static constexpr uint32_t USB_LOOP = 0x04ff0001;   // o modelo do AMP do waveod que manda o som para a wavebox
static constexpr int MENU_AMP = 4;
static constexpr int MENU_NS = 3;           // o waveod não tem efeitos para ele: fora da tela
static constexpr int PLACES = CAT_MENUS;          // 12 na box; na pedaleira os menus sem o NS, 11
static constexpr int CHIP_W = 60, CHIP_H = 44, PITCH_X = 70, CHIP_X = 36, ROW_1 = 49, ROW_2 = 102;
static constexpr int BAR_Y = 161, PARAM_Y = 207;
static constexpr int FULL_PARAMS = 9;       // o de fábrica com mais parâmetros tem 9; os outros, só na tela de edição
static constexpr int DRAG_START = 8;        // px antes de um toque virar arrasto
static constexpr int FULL_TRAVEL = 220;     // px de arrasto do mínimo ao máximo

struct Cell {
  lv_obj_t *box, *label, *value, *track, *fill;
  int param;                                // -1 = vazia
  int bar;
};

static struct {
  lv_obj_t *number, *name, *dsp, *meters, *xruns, *save, *saveIcon, *bt, *wifi;
  lv_obj_t *audio, *audioText;                  // AUDIO CONNECTING... while the box changes the card (!audio 1)
  struct { lv_obj_t *fill, *text; } meter[3];   // DSP, CPU e MEM
  struct { lv_obj_t *box, *icon, *tag; int key, shown; } chip[PLACES];
  lv_obj_t *ghost, *ghostIcon, *ghostTag;
  lv_obj_t *divider, *on, *onText, *model, *tag, *modelName, *cost, *edit, *tvbox;
  lv_obj_t *none;
  Cell cell[3];
  lv_obj_t *prev, *next;
  // por cima da tela de edição
  lv_obj_t *full, *fullTag, *fullName, *fullOn, *fullOnText;
  Cell fullCell[FULL_PARAMS];
  lv_obj_t *fine, *fineName, *fineValue, *fineSlider, *fineRange;
  lv_obj_t *models, *modelsTitle, *modelsDsp, *types, *list;
  lv_obj_t *presets, *presetsPage, *presetsWarn;
  struct { lv_obj_t *box, *number, *name; } presetRow[10];
  lv_obj_t *confirm, *confirmText;
  lv_obj_t *link, *linkText;
  lv_obj_t *toast, *toastText;
  // o roteamento (só na box): os fios, os pontos, a barra dos modos, a lixeira e a escolha do tipo
  lv_obj_t *wire[9], *joint[2], *in, *out, *outText, *outB, *routeBar, *mode[3], *modeText[3], *bin, *pick;
} ui;

static int sel = 2;                         // o bloco escolhido (na pedaleira, o menu)
static int modelKind = 2, modelBlock = 2;   // o menu e o bloco da tela dos efeitos; bloco -1 = um novo
static int addCell;                         // onde o novo entra
static bool routing;                        // a barra e os botões mostram o roteamento
static int jointDrag = -1, jointCol;        // o ponto sendo levado (0 = split, 1 = merge), e para onde
static int page;                            // dos parâmetros, de três em três
static int presetsAt;                       // a página da lista
static int fineParam;
static int dragging = -1, dropAt;           // o bloco que está sendo levado, e para onde
static bool skipClick;                      // o toque virou arrasto ou toque longo
static uint32_t toastUntil, now;
static uint32_t shownRevision = ~0u;

static void refresh();

// ---- Avisos e volta ---------------------------------------------------------

static void toast(const char *text, uint32_t color = C_CLIP) {
  setBorder(ui.toast, color);
  setText(ui.toastText, text);
  show(ui.toast, true);
  toastUntil = now + 2500;
}

static void onClose(lv_event_t *e) {
  show((lv_obj_t *)lv_event_get_user_data(e), false);
  refresh();
}

static void backButton(lv_obj_t *of) {
  lv_obj_t *b = frame(of, 4, 2, 64, 40);
  lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, onClose, LV_EVENT_CLICKED, of);
  chevron(b, 6, false);
}

// ---- A cadeia --------------------------------------------------------------

static bool present(int i) { return i >= 0 && pedal.present[i]; }
static int kind(int i) { const int k = pedal_kind(i); return k < 0 ? 0 : k; }

// ---- O roteamento (a tela de cadeia do waveOD: src/ui/screens/scr_chain.c) ----

static int gapX(int col) { return CHIP_X + col * PITCH_X - (PITCH_X - CHIP_W) / 2; }

// Na box, o bloco de cada célula; levando um, como ficaria ao soltar.
static void cellsNow(int out[PLACES]) {
  for (int i = 0; i < PLACES; i++) out[i] = -1;
  for (int b = 0; b < CAT_MENUS; b++)
    if (present(b) && pedal.route.cell[b] < PLACES) out[pedal.route.cell[b]] = b;
  if (dragging < 0 || dropAt < 0) return;
  const int from = pedal.route.cell[dragging];
  out[from] = out[dropAt];
  out[dropAt] = dragging;
}

// Na pedaleira: os menus na ordem da tela, sem o NS; levando um bloco, como ficaria ao soltar.
static int placesNow(uint8_t out[PLACES]) {
  int n = 0, blocks = 0;
  for (int i = 0; i < CAT_MENUS; i++)
    if (pedal.order[i] != MENU_NS && present(pedal.order[i]) && pedal.order[i] != dragging) out[n++] = pedal.order[i];
  if (dragging >= 0) {
    const int to = LV_CLAMP(0, dropAt, n);
    memmove(out + to + 1, out + to, n - to);
    out[to] = dragging;
    n++;
  }
  blocks = n;
  for (int i = 0; i < CAT_MENUS; i++)
    if (pedal.order[i] != MENU_NS && !present(pedal.order[i])) out[n++] = pedal.order[i];
  return blocks;
}

static void placeXY(int i, int *x, int *y) {
  *x = CHIP_X + (i % 6) * PITCH_X;
  *y = i < 6 ? ROW_1 : ROW_2;
}

static void toggle(int menu) {
  if (!present(menu)) return;
  const cat_effect *e = pedal_effect(menu);
  const bool on = !pedal.on[menu];
  if (on && e && !pedal_fits(menu, 0, e->cost)) {
    toast("Sem DSP para ligar este bloco");
    return;
  }
  pedal_on(menu, on);
  refresh();
}

static void openModels();
static void openKinds(int cell);

static void pointer(lv_point_t *p) { lv_indev_get_point(lv_indev_active(), p); }

static int placeUnder(const lv_point_t &p) {
  const int row = p.y >= (ROW_1 + CHIP_H + ROW_2) / 2;
  return row * 6 + LV_CLAMP(0, (p.x - CHIP_X + (PITCH_X - CHIP_W) / 2) / PITCH_X, 5);
}

static bool overBin(const lv_point_t &p) { return pedal.routed && p.y >= BAR_Y - 4; }

static void moveGhost() {
  lv_point_t p;
  pointer(&p);
  // acima do dedo, para dar para ver o que está sendo levado
  lv_obj_set_pos(ui.ghost, LV_CLAMP(0, p.x - CHIP_W / 2, W - CHIP_W), LV_CLAMP(0, p.y - CHIP_H - 14, H - CHIP_H));
  const int to = overBin(p) ? -1 : placeUnder(p);
  if (to != dropAt) {
    dropAt = to;
    refresh();
  }
}

static void drop() {
  const int key = dragging;
  lv_point_t p;
  pointer(&p);
  if (!pedal.routed) {
    uint8_t place[PLACES], order[CAT_MENUS];
    const int blocks = placesNow(place);
    int n = 0;
    for (int k = 0; k < blocks; k++) order[n++] = place[k];
    for (int k = 0; k < CAT_MENUS; k++)
      if (pedal.order[k] == MENU_NS || !present(pedal.order[k])) order[n++] = pedal.order[k];
    dragging = -1;
    pedal_order(order);
    return;
  }
  dragging = -1;
  if (!present(key)) return;                    // saiu da cadeia enquanto era levado
  if (overBin(p)) {
    pedal_remove(key);
    return;
  }
  struct pedal_route r = pedal.route;
  for (int b = 0; b < CAT_MENUS; b++)
    if (b != key && r.cell[b] == dropAt) r.cell[b] = r.cell[key];
  r.cell[key] = (uint8_t)dropAt;
  pedal_set_route(&r);
}

static void onChip(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e), key = ui.chip[i].key;
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      skipClick = false;
      break;
    case LV_EVENT_LONG_PRESSED:
      if (!present(key) || dragging >= 0) break;
      skipClick = true;
      routing = false;
      sel = dragging = key;
      page = 0;
      dropAt = i;
      lv_image_set_src(ui.ghostIcon, icons_20[cat[kind(key)].icon]);
      setText(ui.ghostTag, cat[kind(key)].tab);
      setBg(ui.ghost, cat[kind(key)].color);
      show(ui.ghost, true);
      refresh();
      moveGhost();
      break;
    case LV_EVENT_PRESSING:
      if (dragging >= 0) moveGhost();
      break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
      if (dragging >= 0) {
        show(ui.ghost, false);
        drop();
        refresh();
      }
      break;
    case LV_EVENT_CLICKED:
      if (skipClick) break;
      routing = false;
      page = 0;
      if (pedal.routed && !present(key)) {  // um lugar vazio: o tipo, depois o efeito
        openKinds(i);
      } else if (!present(key)) {           // na pedaleira o lugar vazio já é de um tipo
        sel = key;
        openModels();
      } else {
        sel = key;
      }
      refresh();
      break;
    default:
      break;
  }
}

static void openRouting(int at) {
  if (!pedal.routed) return;
  routing = true;
  page = at;
  refresh();
}

static void setMode(int mode) {
  struct pedal_route r = pedal.route;
  r.mode = (uint8_t)mode;
  if (mode == PEDAL_PARALLEL) {             // como no waveOD: o merge depois do split
    if (r.split > 5) r.split = 5;
    if (r.merge <= r.split || r.merge > 6) r.merge = (uint8_t)(r.split + 1);
  }
  page = 0;
  pedal_set_route(&r);
  refresh();
}

// Os pontos: tocar mostra os parâmetros, arrastar muda a coluna; o merge levado até a saída separa as saídas.
static void onJoint(lv_event_t *e) {
  const int which = (int)(intptr_t)lv_event_get_user_data(e);
  lv_point_t p;
  pointer(&p);
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      skipClick = false;
      jointCol = which ? pedal.route.merge : pedal.route.split;
      break;
    case LV_EVENT_PRESSING: {
      int col = (p.x - gapX(0) + PITCH_X / 2) / PITCH_X;
      if (which) col = p.x > W - 14 ? 7 : LV_CLAMP(pedal.route.split + 1, col, 6);
      else col = LV_CLAMP(0, col, pedal.route.mode == PEDAL_PARALLEL ? pedal.route.merge - 1 : 5);
      if (col != jointCol) {
        skipClick = true;
        jointDrag = which;
        jointCol = col;
        refresh();
      }
      break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
      if (jointDrag >= 0) {
        struct pedal_route r = pedal.route;
        if (jointCol == 7) r.mode = PEDAL_DUAL;
        else (jointDrag ? r.merge : r.split) = (uint8_t)jointCol;
        jointDrag = -1;
        pedal_set_route(&r);
        refresh();
      }
      break;
    case LV_EVENT_CLICKED:
      if (!skipClick) openRouting(which);
      break;
    default:
      break;
  }
}

// ---- Parâmetros ------------------------------------------------------------

struct Range { float min, max, step; bool synced, toggle; };

static Range rangeOf(const cat_param &p) {
  const bool synced = p.sync >> 4 == 1 && pedal.knob[sel][p.sync & 15] >= 0.5f;
  if (synced) return {0, 10, 1, true, false};
  return {p.min, p.max, p.step, false, p.min == 0 && p.max == 1 && p.step == 1};
}

static int stepsOf(const Range &r) { return (int)((r.max - r.min) / r.step + 0.5f); }
static int stepAt(const Range &r, float v) { return LV_CLAMP(0, (int)((v - r.min) / r.step + 0.5f), stepsOf(r)); }

static void valueText(char *to, size_t n, const Range &r, float v) {
  static const char *const divisions[] = {"1/1", "1/2", "1/2D", "1/2T", "1/4", "1/4D", "1/4T", "1/8", "1/8D", "1/8T", "1/16"};
  if (r.synced) snprintf(to, n, "%s", divisions[LV_CLAMP(0, (int)(v + 0.5f), 10)]);
  else if (r.toggle) snprintf(to, n, "%s", v >= 0.5f ? "ON" : "OFF");
  else {
    const bool tenths = r.step < 0.999f;
    const int k = (int)lroundf(v * (tenths ? 10 : 1)), a = k < 0 ? -k : k;
    if (tenths) snprintf(to, n, "%s%d.%d", k < 0 ? "-" : "", a / 10, a % 10);
    else snprintf(to, n, "%d", k);
  }
}

static void setJoint(int which, int value) {
  struct pedal_route r = pedal.route;
  r.joint[which] = (uint8_t)LV_CLAMP(0, value, 100);
  pedal_set_route(&r);
  refresh();
}

static void setStep(int param, int step) {
  if (routing) {                            // os do roteamento vão de 0 a 100, de um em um
    setJoint(param, step);
    return;
  }
  const cat_effect *e = pedal_effect(sel);
  if (!e || param < 0 || param >= e->nparams) return;
  const Range r = rangeOf(e->params[param]);
  const int top = stepsOf(r);
  step = LV_CLAMP(0, step, top);
  pedal_knob(sel, e->params[param].knob, step == top ? r.max : r.min + step * r.step);
  refresh();
}

static void upper(char *to, size_t n, const char *from) {
  size_t i = 0;
  for (; i < n - 1 && from[i]; i++) to[i] = from[i] >= 'a' && from[i] <= 'z' ? from[i] - 32 : from[i];
  to[i] = 0;
}

static const char *const jointNames[6] = {"BALANCE", "NÍVEL A", "NÍVEL B", "MIX", "PAN A", "PAN B"};

static void jointShow(Cell *c, int param) {
  const bool used = param < 6 && (pedal.route.mode == PEDAL_PARALLEL || (pedal.route.mode == PEDAL_DUAL && param < 3));
  c->param = used ? param : -1;
  char value[12] = "";
  if (used) {
    const int v = pedal.route.joint[param], w = c->bar * v / 100;
    snprintf(value, sizeof value, "%d", v);
    if (lv_obj_get_style_width(c->fill, LV_PART_MAIN) != w) lv_obj_set_width(c->fill, w);
  }
  setText(c->label, used ? jointNames[param] : "");
  setText(c->value, value);
  setColor(c->value, C_TEXT);
  setBg(c->fill, C_ACC);
  show(c->track, used);
}

static void openFine(int param);
static void setJoint(int which, int value);

static void onJointCell(lv_event_t *e, Cell *c) {
  static lv_point_t from;
  static int was;
  lv_point_t at;
  pointer(&at);
  if (c->param < 0) return;
  if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
    skipClick = false;
    from = at;
    was = pedal.route.joint[c->param];
  } else if (lv_event_get_code(e) == LV_EVENT_PRESSING) {
    if (!skipClick && LV_ABS(at.x - from.x) < DRAG_START) return;
    skipClick = true;
    setJoint(c->param, was + (at.x - from.x) * 100 / FULL_TRAVEL);
  } else if (lv_event_get_code(e) == LV_EVENT_CLICKED && !skipClick) {
    openFine(c->param);                     // como nos efeitos: tocar abre o ajuste fino
  }
}

static void cellShow(Cell *c, int param) {
  const cat_effect *e = pedal_effect(sel);
  const bool used = e && param < e->nparams;
  c->param = used ? param : -1;
  char name[24] = "", value[12] = "";
  if (used) {
    const cat_param &p = e->params[param];
    const Range r = rangeOf(p);
    const float v = pedal.knob[sel][p.knob];
    upper(name, sizeof name, p.name);
    valueText(value, sizeof value, r, v);
    const int w = (int)(c->bar * (v - r.min) / (r.max - r.min) + 0.5f);
    if (lv_obj_get_style_width(c->fill, LV_PART_MAIN) != LV_CLAMP(0, w, c->bar)) lv_obj_set_width(c->fill, LV_CLAMP(0, w, c->bar));
  }
  setText(c->label, name);
  setText(c->value, value);
  setColor(c->value, pedal.on[sel] ? C_TEXT : C_LABEL);
  setBg(c->fill, pedal.on[sel] ? C_ACC : C_OFF);
  show(c->track, used);
}

static void openFine(int param) {
  fineParam = param;
  show(ui.fine, true);
  refresh();
}

static void onCell(lv_event_t *e) {
  static lv_point_t from;
  static int fromStep;
  Cell *c = (Cell *)lv_event_get_user_data(e);
  if (routing) {
    onJointCell(e, c);
    return;
  }
  const cat_effect *fx = pedal_effect(sel);
  if (!fx || c->param < 0 || c->param >= fx->nparams) return;
  const cat_param &p = fx->params[c->param];
  const Range r = rangeOf(p);
  lv_point_t at;
  pointer(&at);
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      skipClick = false;
      from = at;
      fromStep = stepAt(r, pedal.knob[sel][p.knob]);
      break;
    case LV_EVENT_PRESSING: {
      int dx = at.x - from.x;
      if (r.toggle) break;
      if (!skipClick) {
        if (LV_ABS(dx) < DRAG_START) break;
        skipClick = true;
        from.x += dx > 0 ? DRAG_START : -DRAG_START;    // sem salto quando começa
        dx = at.x - from.x;
      }
      setStep(c->param, fromStep + (int)lroundf((float)dx * stepsOf(r) / FULL_TRAVEL));
      break;
    }
    case LV_EVENT_CLICKED:
      if (skipClick) break;
      if (r.toggle) setStep(c->param, pedal.knob[sel][p.knob] < 0.5f);
      else openFine(c->param);
      break;
    default:
      break;
  }
}

static void cellCreate(Cell *c, lv_obj_t *parent, int x, int y, int w, int h) {
  c->box = box(parent, x, y, w, h);
  c->bar = w - 28;
  c->label = at(c->box, 14, 8, &gp_bold_13, C_LABEL);
  lv_label_set_long_mode(c->label, LV_LABEL_LONG_CLIP);
  lv_obj_set_size(c->label, w - 18, 16);
  c->value = at(c->box, 13, 26, &gp_title_27, C_TEXT);
  c->track = rect(c->box, 14, h - 20, c->bar, 6, C_TRACK);
  c->fill = rect(c->track, 0, 0, 0, 6, C_ACC);
  c->param = -1;
  lv_obj_add_flag(c->box, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(c->box, rgb(0x151412), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(c->box, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_add_event_cb(c->box, onCell, LV_EVENT_ALL, c);
}

static void onPage(lv_event_t *e) {
  const cat_effect *fx = pedal_effect(sel);
  const int pages = fx ? (fx->nparams + 2) / 3 : 1;
  page = LV_CLAMP(0, page + (int)(intptr_t)lv_event_get_user_data(e), (routing ? (pedal.route.mode == PEDAL_PARALLEL ? 2 : 1) : pages) - 1);
  refresh();
}

// ---- Ajuste fino de um parâmetro -------------------------------------------

// O que o ajuste fino mostra: um parâmetro do efeito, ou um do roteamento.
static float fineAt(const cat_param &p) { return routing ? pedal.route.joint[fineParam] : pedal.knob[sel][p.knob]; }

static const cat_param *finePar() {
  if (routing) {
    static const uint8_t def[6] = {50, 100, 100, 50, 50, 50};
    static cat_param p;
    if (fineParam >= 6) return nullptr;
    p = {};
    p.name = jointNames[fineParam];
    p.max = 100;
    p.step = 1;
    p.def = def[fineParam];
    return &p;
  }
  const cat_effect *e = pedal_effect(sel);
  return e && fineParam < e->nparams ? &e->params[fineParam] : nullptr;
}

static void onFineSlider(lv_event_t *) { setStep(fineParam, lv_slider_get_value(ui.fineSlider)); }

static void onFineStep(lv_event_t *e) {
  static int repeats;
  const lv_event_code_t code = lv_event_get_code(e);
  const cat_param *p = finePar();
  if (code == LV_EVENT_PRESSED) repeats = 0;
  if (!p || (code != LV_EVENT_SHORT_CLICKED && code != LV_EVENT_LONG_PRESSED_REPEAT)) return;
  const Range r = rangeOf(*p);
  // segurando, acelera: 1, depois 1% e depois 5% do curso por vez
  const int many = code == LV_EVENT_SHORT_CLICKED || ++repeats < 10 ? 1 : LV_MAX(1, stepsOf(r) / (repeats < 30 ? 100 : 20));
  setStep(fineParam, stepAt(r, fineAt(*p)) + many * (int)(intptr_t)lv_event_get_user_data(e));
}

static void onFineDefault(lv_event_t *) {
  const cat_param *p = finePar();
  if (!p) return;
  const Range r = rangeOf(*p);
  setStep(fineParam, r.synced ? 4 : stepAt(r, p->def));
}

static lv_obj_t *card(lv_obj_t *of, int w, int h) {
  lv_obj_set_style_bg_color(of, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(of, LV_OPA_60, 0);
  lv_obj_add_event_cb(of, onClose, LV_EVENT_CLICKED, of);       // tocar fora fecha
  lv_obj_t *c = frame(of, (W - w) / 2, (H - h) / 2, w, h, C_DIM, 8);
  lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  return c;
}

static void fineCreate() {
  ui.fine = layer();
  lv_obj_t *c = card(ui.fine, 456, 236);
  ui.fineName = at(c, 18, 16, &gp_bold_16, C_LABEL);
  lv_obj_t *b = button(c, 278, 8, 96, 36, onFineDefault);
  in(b, &gp_bold_13, C_LABEL, "PADRÃO");
  b = button(c, 382, 8, 64, 36, [](lv_event_t *) { show(ui.fine, false); });
  in(b, &gp_bold_16, C_TEXT, "OK");
  ui.fineValue = label(c, &gp_hero_58, C_TEXT);
  lv_obj_align(ui.fineValue, LV_ALIGN_TOP_MID, 0, 62);
  for (int way = -1; way <= 1; way += 2) {
    b = frame(c, way < 0 ? 18 : 366, 62, 72, 64);
    lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, onFineStep, LV_EVENT_ALL, (void *)(intptr_t)way);
    lv_obj_t *l = in(b, &gp_title_27, C_TEXT, way < 0 ? "\xE2\x88\x92" : "+");
    (void)l;
  }
  ui.fineSlider = lv_slider_create(c);
  lv_obj_remove_style_all(ui.fineSlider);
  lv_obj_set_pos(ui.fineSlider, 30, 166);
  lv_obj_set_size(ui.fineSlider, 396, 12);
  lv_obj_set_ext_click_area(ui.fineSlider, 22);
  for (int part : {LV_PART_MAIN, LV_PART_INDICATOR, LV_PART_KNOB}) {
    lv_obj_set_style_bg_opa(ui.fineSlider, LV_OPA_COVER, part);
    lv_obj_set_style_radius(ui.fineSlider, part == LV_PART_KNOB ? LV_RADIUS_CIRCLE : 6, part);
    lv_obj_set_style_bg_color(ui.fineSlider, rgb(part == LV_PART_MAIN ? C_TRACK : part == LV_PART_KNOB ? C_TEXT : C_ACC), part);
  }
  lv_obj_set_style_pad_all(ui.fineSlider, 10, LV_PART_KNOB);
  lv_obj_add_event_cb(ui.fineSlider, onFineSlider, LV_EVENT_VALUE_CHANGED, nullptr);
  ui.fineRange = at(c, 18, 206, &gp_text_15, C_OFF);
  lv_obj_set_width(ui.fineRange, 420);
  lv_obj_set_style_text_align(ui.fineRange, LV_TEXT_ALIGN_CENTER, 0);
}

static void fineShow() {
  const cat_param *p = finePar();
  if (!p) {
    show(ui.fine, false);
    return;
  }
  const Range r = rangeOf(*p);
  char text[40], a[12], b[12];
  upper(text, sizeof text, p->name);
  setText(ui.fineName, text);
  valueText(text, sizeof text, r, fineAt(*p));
  setText(ui.fineValue, text);
  valueText(a, sizeof a, r, r.min);
  valueText(b, sizeof b, r, r.max);
  snprintf(text, sizeof text, "%s a %s", a, b);
  setText(ui.fineRange, text);
  lv_slider_set_range(ui.fineSlider, 0, stepsOf(r));
  lv_slider_set_value(ui.fineSlider, stepAt(r, fineAt(*p)), LV_ANIM_OFF);
}

// ---- Todos os parâmetros ---------------------------------------------------

static void fullCreate() {
  ui.full = layer();
  backButton(ui.full);
  ui.fullTag = at(ui.full, 84, 14, &gp_bold_16, C_TEXT);
  ui.fullName = at(ui.full, 130, 11, &gp_value_20, C_TEXT);
  ui.fullOn = button(ui.full, 394, 2, 82, 40, [](lv_event_t *) { toggle(sel); });
  ui.fullOnText = in(ui.fullOn, &gp_bold_16, C_TEXT);
  for (int i = 0; i < FULL_PARAMS; i++) cellCreate(&ui.fullCell[i], ui.full, (i % 3) * 160, 47 + (i / 3) * 91, 160, 90);
  for (int i = 0; i < 3; i++) rect(ui.full, 0, 46 + i * 91, W, 1, C_LINE);
  for (int i = 1; i < 3; i++) rect(ui.full, i * 160, 46, 1, H - 46, C_LINE);
}

// ---- Escolha do efeito -----------------------------------------------------

static const char *typeShown = "";

static void listShow();

static void onModel(lv_event_t *e) {
  const cat_effect *fx = pedal_effect_at(modelKind, (int)(intptr_t)lv_event_get_user_data(e));
  if (!fx) return;
  const bool there = present(modelBlock), on = there && pedal.on[modelBlock];
  if (there && fx->id == pedal.id[modelBlock]) return;
  if ((on || !there) && !pedal_fits(there ? modelBlock : -1, addCell, fx->cost)) toast("Passa do DSP: o bloco fica desligado");
  if (there) {
    pedal_model(modelBlock, fx);
  } else if (!pedal.routed) {
    pedal_model(modelBlock = modelKind, fx);
  } else {
    modelBlock = pedal_add(modelKind, addCell, fx);
    if (modelBlock < 0) {
      toast("Sem lugar na cadeia");
      return;
    }
    sel = modelBlock;
  }
  page = 0;
  listShow();
  refresh();
}

static lv_obj_t *column(int x, int w) {
  lv_obj_t *o = box(ui.models, x, 50, w, H - 50);
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_set_style_bg_color(o, rgb(C_OFF), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_SCROLLBAR);
  lv_obj_set_style_width(o, 3, LV_PART_SCROLLBAR);
  return o;
}

static lv_obj_t *row(lv_obj_t *of, int i, int w, const char *text, bool chosen, lv_event_cb_t cb, int arg) {
  lv_obj_t *o = button(of, 0, i * 46, w, 42, cb, arg);
  setBg(o, chosen ? C_TRACK : C_BG);
  setBorder(o, chosen ? cat[modelKind].color : C_LINE);
  lv_obj_t *l = label(o, &gp_bold_16, chosen ? C_TEXT : C_LABEL, text);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
  return o;
}

static void listShow() {
  lv_obj_clean(ui.list);
  const cat_effect *now = present(modelBlock) ? pedal_effect(modelBlock) : nullptr;
  int n = 0, chosenAt = -1;
  if (vfxSlot(modelKind)) {       // o primeiro: a vitrine do site, já neste tipo (na wavebox, as versões dela)
    const VfxItem *all;
    const int total = vfxList(&all);
    int same = 0;
    for (int i = 0; i < total; i++) same += all[i].menu == modelKind;
    lv_obj_t *o = button(ui.list, 0, n++ * 46, 306, 42, [](lv_event_t *) { shopOpen(modelKind); });
    setBorder(o, C_ACC);
    lv_obj_align(label(o, &gp_bold_16, C_ACC, "+ Efeito VFX"), LV_ALIGN_LEFT_MID, 10, 0);
    char text[12] = "";
    if (same) snprintf(text, sizeof text, "%d", same);
    lv_obj_align(label(o, &gp_text_15, C_OFF, text), LV_ALIGN_RIGHT_MID, -10, 0);
  }
  for (int i = 0; i < pedal_effects(modelKind); i++) {
    const cat_effect &e = *pedal_effect_at(modelKind, i);
    if (strcmp(e.type, typeShown)) continue;
    const bool chosen = now == &e, fits = pedal_fits(present(modelBlock) ? modelBlock : -1, addCell, e.cost);
    lv_obj_t *o = row(ui.list, n, 306, e.name, chosen, onModel, i);
    char cost[12];
    snprintf(cost, sizeof cost, "%d%%", e.cost);
    lv_obj_t *l = label(o, &gp_text_15, fits ? C_OFF : C_CLIP, cost);
    lv_obj_align(l, LV_ALIGN_RIGHT_MID, -10, 0);
    if (chosen) chosenAt = n;
    n++;
  }
  if (chosenAt > 2) lv_obj_scroll_to_y(ui.list, (chosenAt - 2) * 46, LV_ANIM_OFF);
}

static void typesShow();

static void onType(lv_event_t *e) {
  const cat_effect *of = pedal_effect_at(modelKind, (int)(intptr_t)lv_event_get_user_data(e));
  if (!of) return;
  typeShown = of->type;
  for (uint32_t i = 0; i < lv_obj_get_child_count(ui.types); i++) {   // sem recriar o botão que está avisando
    lv_obj_t *o = lv_obj_get_child(ui.types, i), *l = lv_obj_get_child(o, 0);
    const bool chosen = !strcmp(lv_label_get_text(l), typeShown);
    setBg(o, chosen ? C_TRACK : C_BG);
    setBorder(o, chosen ? cat[modelKind].color : C_LINE);
    setColor(l, chosen ? C_TEXT : C_LABEL);
  }
  lv_obj_scroll_to_y(ui.list, 0, LV_ANIM_OFF);
  listShow();
}

static void typesShow() {
  lv_obj_clean(ui.types);
  int n = 0, chosenAt = 0;
  for (int i = 0; i < pedal_effects(modelKind); i++) {
    const char *type = pedal_effect_at(modelKind, i)->type;
    bool known = false;
    for (int k = 0; k < i && !known; k++) known = !strcmp(type, pedal_effect_at(modelKind, k)->type);
    if (known) continue;
    const bool chosen = !strcmp(type, typeShown);
    row(ui.types, n, 146, type, chosen, onType, i);
    if (chosen) chosenAt = n;
    n++;
  }
  lv_obj_scroll_to_y(ui.types, chosenAt > 3 ? (chosenAt - 3) * 46 : 0, LV_ANIM_OFF);
}

static void showModels() {
  if (!pedal_effects(modelKind)) return;
  const cat_effect *e = present(modelBlock) ? pedal_effect(modelBlock) : nullptr;
  typeShown = e ? e->type : pedal_effect_at(modelKind, 0)->type;
  lv_obj_scroll_to_y(ui.list, 0, LV_ANIM_OFF);
  typesShow();
  listShow();
  show(ui.models, true);
  refresh();
}

static void openModels() {                  // do bloco escolhido
  if (pedal.routed && !present(sel)) {
    int cells[PLACES], at = 0;
    cellsNow(cells);
    while (at < PLACES - 1 && cells[at] >= 0) at++;
    openKinds(at);
    return;
  }
  modelKind = kind(sel);
  modelBlock = sel;
  showModels();
}

static void openKinds(int cell) {
  addCell = cell;
  show(ui.pick, true);
}

static void kindsCreate() {
  ui.pick = layer();
  lv_obj_t *c = card(ui.pick, 4 * 108 + 20, 3 * 66 + 50);
  at(c, 14, 12, &gp_bold_16, C_LABEL, "ADICIONAR BLOCO");
  int n = 0;
  for (int m = 0; m < CAT_MENUS; m++) {
    if (m == MENU_NS) continue;
    lv_obj_t *b = button(c, 8 + (n % 4) * 108, 40 + (n / 4) * 66, 102, 60, [](lv_event_t *e) {
      show(ui.pick, false);
      modelKind = (int)(intptr_t)lv_event_get_user_data(e);
      modelBlock = -1;
      showModels();
    }, m);
    setBorder(b, cat[m].color);
    lv_obj_t *i = icon(b, icons_20[cat[m].icon], cat[m].color);
    lv_obj_align(i, LV_ALIGN_TOP_MID, 0, 6);
    lv_obj_align(label(b, &gp_bold_13, cat[m].color, cat[m].tab), LV_ALIGN_BOTTOM_MID, 0, -6);
    n++;
  }
}

static void modelsCreate() {
  ui.models = layer();
  backButton(ui.models);
  ui.modelsTitle = at(ui.models, 84, 11, &gp_value_20, C_TEXT);
  ui.modelsDsp = label(ui.models, &gp_bold_16, C_LABEL);
  lv_obj_align(ui.modelsDsp, LV_ALIGN_TOP_RIGHT, -12, 14);
  rect(ui.models, 0, 46, W, 1, C_LINE);
  ui.types = column(6, 150);
  ui.list = column(164, 312);
}

// ---- Presets ---------------------------------------------------------------

static void presetsShow() {
  char text[24];
  for (int i = 0; i < 10; i++) {
    const int n = presetsAt * 10 + i;
    const bool chosen = n == pedal.preset;
    snprintf(text, sizeof text, "%02d", n + 1);
    setText(ui.presetRow[i].number, text);
    setText(ui.presetRow[i].name, pedal.names[n]);
    setBg(ui.presetRow[i].box, chosen ? C_TRACK : C_BG);
    setBorder(ui.presetRow[i].box, chosen ? C_ACC : C_LINE);
    setColor(ui.presetRow[i].name, chosen ? C_TEXT : C_LABEL);
  }
  snprintf(text, sizeof text, "%d a %d", presetsAt * 10 + 1, presetsAt * 10 + 10);
  setText(ui.presetsPage, text);
  show(ui.presetsWarn, pedal.changed);
}

static void presetsCreate() {
  ui.presets = layer();
  backButton(ui.presets);
  at(ui.presets, 84, 4, &gp_value_20, C_TEXT, "Presets");
  ui.presetsWarn = at(ui.presets, 84, 27, &gp_bold_13, C_CLIP, "Trocar perde o que não foi salvo");
  ui.presetsPage = label(ui.presets, &gp_bold_16, C_LABEL);
  lv_obj_align(ui.presetsPage, LV_ALIGN_TOP_MID, 88, 14);
  for (int way = 0; way < 2; way++) {
    lv_obj_t *b = button(ui.presets, 376 + 52 * way, 2, 48, 40, [](lv_event_t *e) {
      const int last = PEDAL_PRESETS / 10 - 1;
      presetsAt += lv_event_get_user_data(e) ? 1 : -1;
      presetsAt = presetsAt < 0 ? last : presetsAt > last ? 0 : presetsAt;
      presetsShow();
    }, way);
    chevron(b, 6, way);
  }
  rect(ui.presets, 0, 46, W, 1, C_LINE);
  for (int i = 0; i < 10; i++) {            // de cima para baixo, duas colunas
    lv_obj_t *b = button(ui.presets, 6 + (i / 5) * 236, 53 + (i % 5) * 53, 232, 48, [](lv_event_t *e) {
      const int n = presetsAt * 10 + (int)(intptr_t)lv_event_get_user_data(e);
      if (n != pedal.preset) pedal_select(n);
      page = 0;
      show(ui.presets, false);
    }, i);
    ui.presetRow[i].box = b;
    ui.presetRow[i].number = at(b, 12, 14, &gp_bold_16, C_ACC);
    ui.presetRow[i].name = at(b, 50, 11, &gp_value_20, C_LABEL);
  }
}

static void confirmCreate() {
  ui.confirm = layer();
  lv_obj_t *c = card(ui.confirm, 380, 160);
  at(c, 20, 18, &gp_bold_16, C_LABEL, "SALVAR POR CIMA DE");
  ui.confirmText = at(c, 20, 44, &gp_title_27, C_TEXT);
  lv_obj_t *b = button(c, 20, 100, 164, 46, [](lv_event_t *) { show(ui.confirm, false); });
  in(b, &gp_bold_16, C_LABEL, "CANCELAR");
  b = button(c, 196, 100, 164, 46, [](lv_event_t *) {
    char text[48];
    show(ui.confirm, false);
    snprintf(text, sizeof text, "%02d  %s", pedal.preset + 1, pedal.name);
    if (!pedal_synced() || strcmp(text, lv_label_get_text(ui.confirmText)))   // mudou na pedaleira enquanto se decidia
      toast("O preset mudou: confira e salve de novo");
    else
      pedal_save();
  });
  setBg(b, C_ACC);
  in(b, &gp_bold_16, C_TEXT, "SALVAR");
}

// ---- A tela de edição ------------------------------------------------------

// Quem roda os efeitos diz como está: três barras no lugar da estimativa "DSP n%" (que fica sem isto, na pedaleira)
static constexpr int METER_X = 204, METER_W = 132, METERS = 3;
static const char *const METER_NAME[METERS] = {"DSP", "CPU", "MEM"};
static constexpr uint32_t METER_COLOR[METERS] = {C_ACC, C_GOOD, 0xE8A33D};

static void meterSet(int i, unsigned percent) {
  char text[16];
  snprintf(text, sizeof text, "%s %u%%", METER_NAME[i], percent);
  setText(ui.meter[i].text, text);
  lv_obj_set_width(ui.meter[i].fill, LV_MAX(1, (int)LV_MIN(percent, 100u) * METER_W / 100));
  setBg(ui.meter[i].fill, percent > 90 ? C_CLIP : METER_COLOR[i]);
  show(ui.meters, true);
  show(ui.dsp, false);
}

void uiXruns(unsigned n) {
  char text[24];
  snprintf(text, sizeof text, "XRUN %u", n);       // sempre à vista: 0 também diz que está limpo
  setText(ui.xruns, text);
  setColor(ui.xruns, n ? C_CLIP : C_GOOD);
}

void uiCpu(unsigned percent) { meterSet(0, percent); }

void uiAudio(int connecting, int up) {
  if (connecting) {
    setText(ui.audioText, "AUDIO CONNECTING... (~10S)");
    setColor(ui.audioText, C_TEXT);
  } else if (!up) {
    setText(ui.audioText, "PLACA AUSENTE");
    setColor(ui.audioText, C_CLIP);
  }
  show(ui.audio, connecting || !up);
}

void uiSys(unsigned cpu, unsigned mem) {
  meterSet(1, cpu);
  meterSet(2, mem);
}

static void metersCreate(lv_obj_t *p) {
  ui.meters = box(p, METER_X, 2, METER_W, 40);
  for (int i = 0; i < METERS; i++) {
    lv_obj_t *track = rect(ui.meters, 0, i * 14, METER_W, 12, C_TRACK);
    ui.meter[i].fill = rect(track, 0, 0, 1, 12, METER_COLOR[i]);
    lv_obj_set_style_bg_opa(ui.meter[i].fill, LV_OPA_50, 0);
    ui.meter[i].text = label(ui.meters, &gp_bold_13, C_TEXT, METER_NAME[i]);   // a legenda, à direita
    lv_obj_align(ui.meter[i].text, LV_ALIGN_TOP_RIGHT, -4, i * 14 - 2);
  }
  ui.xruns = at(ui.meters, 4, -2, &gp_bold_13, C_TEXT);
  show(ui.meters, false);                           // até o primeiro "!cpu"
}

static void editCreate(lv_obj_t *p) {
  lv_obj_t *b = button(p, 4, 2, 196, 40, [](lv_event_t *) {
    presetsAt = pedal.preset < PEDAL_PRESETS ? pedal.preset / 10 : 0;
    presetsShow();
    show(ui.presets, true);
  });
  ui.number = at(b, 12, 9, &gp_value_20, C_ACC);
  ui.name = at(b, 52, 9, &gp_value_20, C_TEXT);
  lv_label_set_long_mode(ui.name, LV_LABEL_LONG_DOT);
  lv_obj_set_size(ui.name, 116, 24);
  lv_obj_align(chevron(b, 4, true), LV_ALIGN_RIGHT_MID, -10, 0);
  ui.dsp = at(p, 233, 14, &gp_bold_16, C_LABEL);
  metersCreate(p);
  ui.audio = rect(p, 90, 126, 300, 52, C_TRACK);   // a faixa no meio da tela, até a placa voltar
  ui.audioText = label(ui.audio, &gp_bold_16, C_TEXT, "AUDIO CONNECTING... (~10S)");
  lv_obj_center(ui.audioText);
  show(ui.audio, false);
  ui.save = button(p, 340, 2, 44, 40, [](lv_event_t *) {
    char text[48];
    if (!pedal.changed) return;
    snprintf(text, sizeof text, "%02d  %s", pedal.preset + 1, pedal.name);
    setText(ui.confirmText, text);
    show(ui.confirm, true);
  });
  ui.saveIcon = icon(ui.save, &icon_save_20, C_TEXT);
  lv_obj_center(ui.saveIcon);
  ui.wifi = box(p, 414, 2, 32, 40);
  onTap(ui.wifi, [](lv_event_t *) { shopWifi(); });
  ui.wifi = icon(ui.wifi, &icon_wifi_20, C_DIM);
  ui.bt = icon(box(p, 446, 2, 30, 40), &icon_bt_20, C_OFF);
#ifdef PEDAL_UART        // pelo cabo: a engrenagem abre os ajustes da box
  lv_obj_t *gear = box(p, 384, 2, 30, 40);
  onTap(gear, [](lv_event_t *) { settingsOpen(); });
  lv_obj_set_ext_click_area(gear, 4);
  icon(gear, &icon_gear_20, C_LABEL);
#endif

  // os fios: o caminho é refeito a cada mudança do roteamento (wiresShow)
  const int first = ROW_1 + CHIP_H / 2, second = ROW_2 + CHIP_H / 2;
  for (int i = 0; i < 9; i++) ui.wire[i] = rect(p, 0, 0, 1, 1, C_BORDER);
  ui.in = frame(p, 2, first - 10, 28, 20, C_BORDER, 10);
  in(ui.in, &gp_bold_13, C_LABEL, "IN");
  lv_obj_add_flag(ui.in, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(ui.in, 12);
  lv_obj_add_event_cb(ui.in, [](lv_event_t *) { openRouting(0); }, LV_EVENT_CLICKED, nullptr);
  ui.out = frame(p, 446, second - 10, 33, 20, C_BORDER, 10);
  ui.outText = in(ui.out, &gp_bold_13, C_LABEL, "OUT");
  ui.outB = frame(p, 446, second - 10, 33, 20, C_BORDER, 10);
  in(ui.outB, &gp_bold_13, C_LABEL, "OUT R");
  for (int i = 0; i < PLACES; i++) {
    int x, y;
    placeXY(i, &x, &y);
    lv_obj_t *o = frame(p, x, y, CHIP_W, CHIP_H);
    ui.chip[i] = {o, icon(o, icons_20[ICON_PLUS], C_DIM), label(o, &gp_bold_13, C_DIM), -1, -1};
    lv_obj_align(ui.chip[i].icon, LV_ALIGN_TOP_MID, 0, 3);
    lv_obj_align(ui.chip[i].tag, LV_ALIGN_BOTTOM_MID, 0, -1);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(o, 4);
    lv_obj_add_event_cb(o, onChip, LV_EVENT_ALL, (void *)(intptr_t)i);
  }

  for (int i = 0; i < 2; i++) {             // o split e o merge, entre dois blocos
    lv_obj_t *o = ui.joint[i] = frame(p, 0, first - 7, 14, 14, C_TEXT, 7);
    setBg(o, C_TEXT);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(o, 12);
    lv_obj_add_event_cb(o, onJoint, LV_EVENT_ALL, (void *)(intptr_t)i);
  }

  ui.divider = rect(p, 0, 154, W, 2, C_LINE);
  ui.on = button(p, 4, BAR_Y, 76, 40, [](lv_event_t *) { toggle(sel); });
  ui.onText = in(ui.on, &gp_bold_16, C_BG);
  ui.model = button(p, 86, BAR_Y, 246, 40, [](lv_event_t *) { openModels(); });
  ui.tag = at(ui.model, 10, 13, &gp_bold_16, C_TEXT);
  ui.modelName = at(ui.model, 52, 9, &gp_value_20, C_TEXT);
  lv_label_set_long_mode(ui.modelName, LV_LABEL_LONG_DOT);
  lv_obj_set_size(ui.modelName, 170, 24);
  lv_obj_align(chevron(ui.model, 4, true), LV_ALIGN_RIGHT_MID, -10, 0);
  ui.cost = at(p, 342, BAR_Y + 12, &gp_text_15, C_OFF);
  ui.edit = button(p, 400, BAR_Y, 76, 40, [](lv_event_t *) {
    show(ui.full, true);
    refresh();
  });
  in(ui.edit, &gp_bold_16, C_TEXT, "EDIT");
  ui.tvbox = button(p, 336, BAR_Y, 60, 40, [](lv_event_t *) { boxScreenOpen(); });
  setBorder(ui.tvbox, C_ACC);
  in(ui.tvbox, &gp_bold_16, C_ACC, "BOX");
  show(ui.tvbox, false);
  ui.routeBar = box(p, 0, BAR_Y - 2, W, 44);
  lv_obj_set_style_bg_opa(ui.routeBar, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(ui.routeBar, rgb(C_BG), 0);
  at(ui.routeBar, 10, 13, &gp_bold_16, C_LABEL, "ROTEAMENTO");
  for (int i = 0; i < 3; i++) {
    static const char *const names[] = {"SÉRIE", "PARALELO", "DUAL L/R"};
    ui.mode[i] = button(ui.routeBar, 148 + i * 110, 2, 106, 40, [](lv_event_t *e) {
      setMode((int)(intptr_t)lv_event_get_user_data(e));
    }, i);
    ui.modeText[i] = in(ui.mode[i], &gp_bold_16, C_LABEL, names[i]);
  }
  ui.bin = frame(p, 4, BAR_Y, W - 8, 40, C_CLIP);
  lv_obj_set_style_bg_opa(ui.bin, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(ui.bin, rgb(C_BG), 0);
  in(ui.bin, &gp_bold_16, C_CLIP, "SOLTE AQUI PARA REMOVER");
  show(ui.routeBar, false);
  show(ui.bin, false);
  rect(p, 0, PARAM_Y - 1, W, 1, C_LINE);

  for (int way = 0; way < 2; way++) {
    b = box(p, way ? W - 38 : 0, PARAM_Y, 38, H - PARAM_Y);
    lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    onTap(b, onPage, way ? 1 : -1);
    (way ? ui.next : ui.prev) = b;
    chevron(b, 6, way);
  }
  for (int k = 0; k < 3; k++) cellCreate(&ui.cell[k], p, 39 + k * 134, PARAM_Y, 133, H - PARAM_Y);
  for (int k = 0; k <= 3; k++) rect(p, 38 + k * 134, PARAM_Y, 1, H - PARAM_Y, C_LINE);
  ui.none = at(p, 60, PARAM_Y + 44, &gp_text_15, C_LABEL, "Toque em + para pôr um efeito aqui");

  ui.ghost = frame(p, 0, 0, CHIP_W, CHIP_H, C_TEXT);
  ui.ghostIcon = icon(ui.ghost, icons_20[ICON_PLUS], C_BG);
  ui.ghostTag = label(ui.ghost, &gp_bold_13, C_BG);
  lv_obj_align(ui.ghostIcon, LV_ALIGN_TOP_MID, 0, 3);
  lv_obj_align(ui.ghostTag, LV_ALIGN_BOTTOM_MID, 0, -1);
  show(ui.ghost, false);
}

static void chipsShow() {
  uint8_t place[PLACES];
  int cells[PLACES];
  const int blocks = pedal.routed ? 0 : placesNow(place);
  if (pedal.routed) cellsNow(cells);
  for (int i = 0; i < PLACES; i++) {
    auto &c = ui.chip[i];
    show(c.box, pedal.routed || i < CAT_MENUS - 1);
    if (!pedal.routed && i >= CAT_MENUS - 1) continue;
    const int key = pedal.routed ? cells[i] : place[i];
    const bool used = pedal.routed ? key >= 0 : i < blocks;
    const bool on = used && pedal.on[key], chosen = used && !routing && key == sel, held = used && key == dragging;
    const int menu = key < 0 ? 0 : kind(key);
    const uint32_t color = cat[menu].color;
    const int shown = used ? menu : key < 0 ? 2 * CAT_MENUS : menu + CAT_MENUS;
    if (c.shown != shown) lv_image_set_src(c.icon, icons_20[used ? cat[menu].icon : ICON_PLUS]);
    c.shown = shown;
    c.key = key;
    char tag[16] = "";                      // dois do mesmo tipo levam o número
    if (key >= 0) {
      int nth = 0, of = 0;
      if (pedal.routed && used)
        for (int x = 0; x < PLACES; x++)
          if (cells[x] >= 0 && kind(cells[x]) == menu) {
            of++;
            if (x <= i) nth++;
          }
      if (of > 1) snprintf(tag, sizeof tag, "%s %d", cat[menu].tab, nth);
      else snprintf(tag, sizeof tag, "%s", cat[menu].tab);
    }
    setText(c.tag, tag);
    // como na pedaleira: cheio = o escolhido, moldura colorida = ligado
    const uint32_t fill = held || !chosen ? C_BG : on ? color : C_BORDER;
    const uint32_t border = held ? C_TEXT : chosen ? (on ? color : C_LABEL) : on ? color : used ? C_BORDER : C_LINE;
    const uint32_t ink = held ? C_DIM : chosen ? (on ? C_BG : C_TEXT) : on ? color : used ? C_OFF : C_DIM;
    setBg(c.box, fill);
    setBorder(c.box, border);
    setColor(c.tag, ink);
    setInk(c.icon, ink);
  }
}

static void wire(int i, int x, int y, int w, int h) {
  lv_obj_t *o = ui.wire[i];
  show(o, w > 0 && h > 0);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
}

// Série: a linha 1 continua na 2. Paralelo: a linha 2 inteira sai do split e volta no merge, na linha 1.
// Dual: a linha 1 vai à saída esquerda, a 2 à direita.
static void wiresShow() {
  const int first = ROW_1 + CHIP_H / 2, second = ROW_2 + CHIP_H / 2, mid = (ROW_1 + CHIP_H + ROW_2) / 2;
  const int mode = pedal.routed ? pedal.route.mode : PEDAL_SERIES;
  const int split = jointDrag == 0 ? jointCol : pedal.route.split;
  const int merge = jointDrag == 1 ? LV_MIN(jointCol, 6) : pedal.route.merge;
  const bool dual = mode == PEDAL_DUAL || (jointDrag == 1 && jointCol == 7);
  const int xs = gapX(split), xm = gapX(merge);
  for (int i = 0; i < 9; i++) wire(i, 0, 0, 0, 0);
  if (mode == PEDAL_SERIES) {
    wire(0, 20, first, 446, 1);
    wire(1, 465, first, 1, mid - first);
    wire(2, 14, mid, 452, 1);
    wire(3, 14, mid, 1, second - mid);
    wire(4, 14, second, 436, 1);
  } else {
    wire(0, 20, first, 444, 1);
    wire(1, xs, first, 1, mid - first);
    wire(2, 14, mid, xs - 14, 1);
    wire(3, 14, mid, 1, second - mid);
    wire(4, 14, second, dual ? 436 : 452, 1);
    if (!dual) {
      wire(5, 465, mid, 1, second - mid);
      wire(6, xm, mid, 466 - xm, 1);
      wire(7, xm, first, 1, mid - first);
    }
  }
  lv_obj_set_y(ui.out, (mode == PEDAL_SERIES ? second : first) - 10);
  setText(ui.outText, dual ? "OUT L" : "OUT");
  show(ui.outB, dual);
  show(ui.joint[0], mode != PEDAL_SERIES);
  show(ui.joint[1], mode == PEDAL_PARALLEL && !dual);
  lv_obj_set_x(ui.joint[0], xs - 7);
  lv_obj_set_x(ui.joint[1], xm - 7);
}

static void onButton(lv_obj_t *b, lv_obj_t *text) {
  const bool on = pedal.on[sel];
  setBg(b, on ? cat[kind(sel)].color : C_BG);
  setBorder(b, on ? cat[kind(sel)].color : C_OFF);
  setText(text, on ? "ON" : "OFF");
  setColor(text, on ? C_BG : C_LABEL);
}

static void refresh() {
  char text[48];
  if (!pedal.ready) return;
  if (!pedal.routed) routing = false;
  if (!present(sel))                            // o preset novo não tem este bloco: o primeiro dele
    for (int i = CAT_MENUS - 1; i >= 0; i--)
      if (present(pedal.order[i]) && kind(pedal.order[i]) != MENU_NS) sel = pedal.order[i];
  const cat_effect *e = present(sel) ? pedal_effect(sel) : nullptr;
  const int pages = routing ? (pedal.route.mode == PEDAL_PARALLEL ? 2 : 1) : e ? LV_MAX(1, (e->nparams + 2) / 3) : 1,
            cost = pedal_cost(), menu = kind(sel);
  page = LV_CLAMP(0, page, pages - 1);

  snprintf(text, sizeof text, "%02d", pedal.preset + 1);
  setText(ui.number, text);
  snprintf(text, sizeof text, "%s%s", pedal.name, pedal.changed ? " *" : "");
  setText(ui.name, text);
  lv_obj_set_x(ui.name, pedal.preset >= 99 ? 58 : 46);
  snprintf(text, sizeof text, "DSP %d%%", cost);
  setText(ui.dsp, text);
  setColor(ui.dsp, cost > 90 ? C_CLIP : C_LABEL);
  setText(ui.modelsDsp, text);
  setColor(ui.modelsDsp, cost > 90 ? C_CLIP : C_LABEL);
  setInk(ui.saveIcon, pedal.changed ? C_TEXT : C_DIM);
  setBorder(ui.save, pedal.changed ? C_ACC : C_LINE);
  chipsShow();
  wiresShow();
  show(ui.routeBar, routing);
  show(ui.bin, pedal.routed && dragging >= 0);
  for (int i = 0; routing && i < 3; i++) {
    const bool chosen = pedal.route.mode == i;
    setBg(ui.mode[i], chosen ? C_ACC : C_BG);
    setBorder(ui.mode[i], chosen ? C_ACC : C_LINE);
    setColor(ui.modeText[i], chosen ? C_BG : C_LABEL);
  }

  setBg(ui.divider, routing ? C_TEXT : cat[menu].color);
  show(ui.on, e);
  show(ui.edit, e);
  show(ui.none, !e);
  onButton(ui.on, ui.onText);
  setText(ui.tag, cat[menu].tab);
  setColor(ui.tag, cat[menu].color);
  setText(ui.modelName, menu == MENU_AMP && present(sel) && pedal.id[sel] == USB_LOOP ? "USB Loop" : e ? e->name : present(sel) ? "Efeito desconhecido" : "Escolher");
  snprintf(text, sizeof text, "%d/%d", page + 1, pages);
  const bool loop = !routing && menu == MENU_AMP && present(sel) && pedal.id[sel] == USB_LOOP;
  show(ui.tvbox, loop);
  setText(ui.cost, pages > 1 && !loop ? text : "");
  for (int k = 0; k < 3; k++)
    if (routing) jointShow(&ui.cell[k], page * 3 + k);
    else cellShow(&ui.cell[k], page * 3 + k);
  if (routing) show(ui.none, false);
  lv_obj_set_style_opa(ui.prev, page > 0 ? LV_OPA_COVER : LV_OPA_20, 0);
  lv_obj_set_style_opa(ui.next, page < pages - 1 ? LV_OPA_COVER : LV_OPA_20, 0);

  if (visible(ui.full)) {
    onButton(ui.fullOn, ui.fullOnText);
    setText(ui.fullTag, cat[menu].tab);
    setColor(ui.fullTag, cat[menu].color);
    setText(ui.fullName, e ? e->name : "");
    for (int k = 0; k < FULL_PARAMS; k++) cellShow(&ui.fullCell[k], k);
  }
  if (visible(ui.models)) {
    const cat_effect *m = present(modelBlock) ? pedal_effect(modelBlock) : nullptr;
    snprintf(text, sizeof text, "%s: %s", cat[modelKind].name, m ? m->name : "escolha um efeito");
    setText(ui.modelsTitle, text);
  }
  if (visible(ui.fine)) fineShow();
  if (visible(ui.presets)) presetsShow();
}

// ----------------------------------------------------------------------------

void uiCreate() {
  lv_obj_t *s = lv_screen_active();
  lv_obj_remove_style_all(s);
  lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s, rgb(C_BG), 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  for (int i = 0; i < CAT_MENUS; i++) pedal.order[i] = i;
  editCreate(s);
  fullCreate();
  modelsCreate();
  kindsCreate();
  fineCreate();
  presetsCreate();
  confirmCreate();

  ui.link = layer();
  lv_obj_t *logo = lv_image_create(ui.link);      // a imagem de abertura (tools/mkboot.py): a marca e "wavebox"
  lv_image_set_src(logo, &boot_logo);
  lv_obj_align(logo, LV_ALIGN_CENTER, 0, -30);
  ui.linkText = label(ui.link, &gp_bold_16, C_LABEL);
  lv_obj_align(ui.linkText, LV_ALIGN_CENTER, 0, 90);
  show(ui.link, true);
  settingsCreate();                                 // antes da vitrine: as janelas de Wi-Fi dela abrem por cima dos ajustes
  shopCreate();
  boxCreate();
  if (VNC_ON) vncScreenCreate();
  logScreenCreate();
  lv_obj_move_foreground(ui.audio);                 // a faixa da placa por cima da tela de edição e dos demais componentes

  ui.toast = frame(s, 0, 0, 340, 44, C_CLIP, 8);
  lv_obj_align(ui.toast, LV_ALIGN_BOTTOM_MID, 0, -12);
  ui.toastText = in(ui.toast, &gp_bold_16, C_TEXT);
  show(ui.toast, false);
}

void uiShow(int link, uint32_t nowMs) {
  now = nowMs;
  vfxNative(pedal_own());                       // a wavebox traz as versões vfx-arm64 da vitrine; a pedaleira, as da GP-150
  shopShow();
  boxScreenShow(nowMs);
  settingsShow(nowMs);
  if (VNC_ON) vncScreenShow(nowMs);
  const bool ready = !link && pedal.ready;
  // a abertura fica pelo menos 2 s na tela, ao ligar e cada vez que a conexão cai (a wavebox reiniciando)
  static uint32_t bootAt;
  if (!ready && !visible(ui.link)) bootAt = now;
  const bool booting = !ready || (int32_t)(now - bootAt) < 2000;
  if (!ready && !visible(ui.link)) {
    for (lv_obj_t *o : {ui.full, ui.models, ui.fine, ui.presets, ui.confirm, ui.ghost}) show(o, false);
    dragging = -1;
  }
  show(ui.link, booting);
#ifdef PEDAL_UART
  setText(ui.linkText, link == 1 ? "Procurando a wavebox..." : link == 2 ? "Conectando..." : "Lendo o preset...");
#else
  setText(ui.linkText, link == 1 ? "Procurando a GP-150..." : link == 2 ? "Conectando..." : "Lendo o preset...");
#endif
  setInk(ui.bt, ready ? C_GOOD : C_OFF);
  const NetState net = netState();              // o rádio só liga para buscar: cinza = há uma rede guardada
  setInk(ui.wifi, net == NetState::Idle ? (netUp() ? C_GOOD : netSaved()[0] ? C_LABEL : C_DIM)
                  : net == NetState::Scanning || net == NetState::Joining ? C_ACC : C_GOOD);
  if (pedal.refused) {
    pedal.refused = 0;
    toast("A pedaleira recusou: sem DSP para o bloco");
  }
  if (pedal.saved) {
    pedal.saved = 0;
    toast("Salvo", C_GOOD);
  }
  if (pedal.lost) {
    pedal.lost = 0;
    toast("A pedaleira não respondeu ao último ajuste");
  }
  if (toastUntil && (int32_t)(now - toastUntil) >= 0) {
    toastUntil = 0;
    show(ui.toast, false);
  }
  static uint32_t shownEffects;
  if (shownEffects != pedal.effects) {          // os instalados foram lidos de novo: os textos de antes não valem mais
    shownEffects = pedal.effects;
    const cat_effect *e = pedal_effect(sel);
    typeShown = e ? e->type : pedal_effects(sel) ? pedal_effect_at(sel, 0)->type : "";
    if (visible(ui.models)) {
      typesShow();
      listShow();
    }
    shownRevision = pedal.revision - 1;
  }
  if (shownRevision != pedal.revision) {
    shownRevision = pedal.revision;
    refresh();
  }
}
