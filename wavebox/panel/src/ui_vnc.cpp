#include "ui_vnc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_parts.h"
#include "vnc.h"

enum class Phase { Idle, Asking, Dialing };
static constexpr uint32_t ASK_MS = 1000, WAIT_MS = 45000;

static struct {
  lv_obj_t *page, *view, *text, *close, *bar, *barButton, *keys, *shiftText;
} ui;
static Phase phase;
static uint32_t now, asked, since, drawn;
static bool boxRun, shift, barOpen, keysOpen;
static char *boxIps;                              // 96, na PSRAM
static int boxPort = 5900;
static const uint16_t *shown;

// ---- A resposta do waveod ---------------------------------------------------

void vncScreenLine(const char *line) {
  if (!boxIps) return;
  boxRun = strstr(line, "|run=1") != nullptr;
  if (const char *at = strstr(line, "|port=")) boxPort = atoi(at + 6);
  if (const char *at = strstr(line, "|ips=")) {
    at += 5;
    size_t n = strcspn(at, "|\r\n");
    if (n >= 96) n = 95;
    memcpy(boxIps, at, n);
    boxIps[n] = 0;
  }
}

// ---- As peças ---------------------------------------------------------------

static void say(const char *t) {
  setText(ui.text, t);
  show(ui.text, t[0] != 0);
}

static void finish() {
  vncStop();
  vncSend("off");
  phase = Phase::Idle;
  keysOpen = barOpen = false;
  show(ui.keys, false);
  show(ui.bar, false);
  show(ui.page, false);
}

static void wheel(int dir) {                      // 8 para cima, 16 para baixo: um clique da roda
  vncPointer(W / 2, H / 2, dir);
  vncPointer(W / 2, H / 2, 0);
}

static void key(uint32_t sym) {
  vncKey(sym, true);
  vncKey(sym, false);
}

static void onView(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  lv_point_t p;
  lv_indev_t *in = lv_indev_active();
  if (!in) return;
  lv_indev_get_point(in, &p);
  if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) vncPointer(p.x, p.y, 1);
  else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) vncPointer(p.x, p.y, 0);
}

static void toolbar(bool open) {
  barOpen = open;
  show(ui.bar, open);
  setText(lv_obj_get_child(ui.barButton, 0), open ? ">" : "<");
}

static void keyboardShow(bool open) {
  keysOpen = open;
  show(ui.keys, open);
}

// O teclado: cada tecla manda o keysym do X11 (os caracteres ASCII valem o próprio código).
static const char *const ROWS[] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm.:/", "@_?=&#%+~;"};

static void onKey(lv_event_t *e) {
  const int c = (int)(intptr_t)lv_event_get_user_data(e);
  uint32_t sym = (uint32_t)c;
  if (shift && c >= 'a' && c <= 'z') sym = (uint32_t)(c - 32);
  key(sym);
  if (shift) {
    shift = false;
    setText(ui.shiftText, "abc");
  }
}

static lv_obj_t *tool(lv_obj_t *parent, int x, int y, int w, int h, const char *name, lv_event_cb_t cb, int arg = 0) {
  lv_obj_t *b = button(parent, x, y, w, h, cb, arg);
  lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
  in(b, &gp_bold_13, C_TEXT, name);
  return b;
}

// ---- Criar ------------------------------------------------------------------

void vncScreenCreate() {
  boxIps = (char *)lv_malloc(96);
  if (boxIps) boxIps[0] = 0;
  ui.page = layer();
  ui.text = label(ui.page, &gp_bold_16, C_LABEL);
  lv_obj_set_width(ui.text, W - 40);
  lv_obj_set_style_text_align(ui.text, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(ui.text, LV_ALIGN_CENTER, 0, 0);
  ui.view = lv_canvas_create(ui.page);
  lv_obj_set_pos(ui.view, 0, 0);
  lv_obj_add_flag(ui.view, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(ui.view, onView, LV_EVENT_ALL, nullptr);
  show(ui.view, false);

  ui.close = tool(ui.page, W - 68, 4, 64, 30, "FECHAR", [](lv_event_t *) { finish(); });

  // a barra do lado direito: a roda, voltar, o teclado e sair; um botão pequeno a abre
  ui.bar = box(ui.page, W - 44, 40, 44, 5 * 40);
  const struct { const char *name; int id; } B[] = {{"FECH", 0}, {"VOLT", 1}, {"CIMA", 2}, {"BAIX", 3}, {"TECL", 4}};
  for (int i = 0; i < 5; i++)
    tool(ui.bar, 0, i * 40, 42, 36, B[i].name, [](lv_event_t *e) {
      switch ((int)(intptr_t)lv_event_get_user_data(e)) {
        case 0: finish(); break;
        case 1: vncKey(0xffe9, true), key(0xff51), vncKey(0xffe9, false); break;       // Alt+Seta esquerda: voltar
        case 2: wheel(8); wheel(8); break;
        case 3: wheel(16); wheel(16); break;
        case 4: keyboardShow(!keysOpen); break;
      }
    }, B[i].id);
  show(ui.bar, false);
  ui.barButton = tool(ui.page, W - 30, H - 30, 28, 28, "<", [](lv_event_t *) { toolbar(!barOpen); });

  ui.keys = box(ui.page, 0, H - 5 * 28 - 30, W, 5 * 28 + 30);
  lv_obj_set_style_bg_color(ui.keys, rgb(C_BG), 0);
  lv_obj_set_style_bg_opa(ui.keys, LV_OPA_90, 0);
  for (int r = 0; r < 5; r++)
    for (int i = 0; ROWS[r][i]; i++) {
      char t[2] = {ROWS[r][i], 0};
      tool(ui.keys, i * 48, r * 28, 46, 26, t, onKey, ROWS[r][i]);
    }
  lv_obj_t *s = tool(ui.keys, 0, 5 * 28, 90, 26, "abc", [](lv_event_t *) {
    shift = !shift;
    setText(ui.shiftText, shift ? "ABC" : "abc");
  });
  ui.shiftText = lv_obj_get_child(s, 0);
  tool(ui.keys, 96, 5 * 28, 190, 26, "ESPAÇO", [](lv_event_t *) { key(' '); });
  tool(ui.keys, 292, 5 * 28, 90, 26, "APAGA", [](lv_event_t *) { key(0xff08); });
  tool(ui.keys, 388, 5 * 28, 90, 26, "ENTRA", [](lv_event_t *) { key(0xff0d); });
  show(ui.keys, false);
  show(ui.bar, false);
}

void vncScreenOpen() {
  show(ui.page, true);
  show(ui.view, false);
  show(ui.close, true);
  show(ui.barButton, false);
  shown = nullptr;
  boxRun = false;
  if (boxIps) boxIps[0] = 0;
  phase = Phase::Asking;
  since = asked = now;
  say("Ligando o navegador na box...");
  vncSend("on");
}

void vncScreenShow(uint32_t nowMs) {
  now = nowMs;
  if (!visible(ui.page)) return;
  if (phase == Phase::Asking) {
    if (boxRun && boxIps && boxIps[0]) {
      vncStart(boxIps, (uint16_t)boxPort);
      phase = Phase::Dialing;
      say("Conectando...");
    } else if (nowMs - since > WAIT_MS) {
      phase = Phase::Idle;
      say("A box não respondeu.\nO cabo está ligado e o navegador instalado?");
    } else if (nowMs - asked >= ASK_MS) {
      asked = nowMs;
      vncSend("get");
    }
    return;
  }
  if (phase != Phase::Dialing) return;
  const VncState st = vncState();
  if (st == VncState::Failed) {
    phase = Phase::Idle;
    show(ui.view, false);
    show(ui.barButton, false);
    show(ui.close, true);
    char t[80];
    snprintf(t, sizeof t, "Parou: %s", vncError());
    say(t);
    return;
  }
  if (st != VncState::On) return;
  int w, h;
  const uint16_t *f = vncFrame(&w, &h);
  if (!f) return;
  if (f != shown) {
    shown = f;
    lv_canvas_set_buffer(ui.view, (void *)f, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_size(ui.view, w, h);
    show(ui.view, true);
    show(ui.close, false);
    show(ui.barButton, true);
    lv_obj_move_foreground(ui.barButton);
    lv_obj_move_foreground(ui.bar);
    lv_obj_move_foreground(ui.keys);
    say("");
  }
  static uint32_t seen;
  if (vncRevision() != seen && nowMs - drawn >= 40) {
    seen = vncRevision();
    drawn = nowMs;
    lv_obj_invalidate(ui.view);
  }
}
