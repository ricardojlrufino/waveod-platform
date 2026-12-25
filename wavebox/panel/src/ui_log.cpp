#include "ui_log.h"

#include <stdio.h>
#include <string.h>

#include "ui_parts.h"

static constexpr int LINES = 80, LEN = 120;    // as últimas linhas do dmesg (a box manda 80)

static struct {
  lv_obj_t *page, *area, *text, *status;
} ui;
static char *ring;                              // LINES x LEN, na PSRAM
static int head, count;
static char *shown;                             // o texto da tela, na PSRAM: LINES x (LEN + 1)

static void refresh() {
  if (!shown) return;
  shown[0] = 0;
  for (int i = 0; i < count; i++) {
    const int at = (head - count + i + LINES) % LINES;
    strcat(shown, &ring[at * LEN]);
    strcat(shown, "\n");
  }
  setText(ui.text, shown);
  // the newest lines are at the end: show the bottom of the text
  lv_obj_update_layout(ui.text);
  const int over = lv_obj_get_height(ui.text) - lv_obj_get_height(ui.area);
  lv_obj_scroll_to_y(ui.area, over > 0 ? over : 0, LV_ANIM_OFF);
}

static void clear() {
  count = head = 0;
  if (ring) ring[0] = 0;
}

void logLine(const char *text) {
  if (!ring) return;
  if (!strcmp(text, "end")) {                  // a box acabou de mandar o dmesg
    setText(ui.status, count ? "" : "sem linhas");
    refresh();
    return;
  }
  snprintf(&ring[head * LEN], LEN, "%s", text);
  head = (head + 1) % LINES;
  if (count < LINES) count++;
  if (visible(ui.page)) refresh();
}

void logScreenCreate() {
  ring = (char *)lv_malloc(LINES * LEN);
  shown = (char *)lv_malloc(LINES * (LEN + 1));
  if (ring) ring[0] = 0;
  if (shown) shown[0] = 0;
  ui.page = layer();
  show(ui.page, false);

  at(ui.page, 10, 10, &gp_bold_13, C_ACC, "LOG DA BOX (DMESG)");
  ui.status = at(ui.page, 190, 10, &gp_text_15, C_LABEL);

  lv_obj_t *close = button(ui.page, W - 68, 4, 64, 30, [](lv_event_t *) { show(ui.page, false); });
  in(close, &gp_bold_13, C_TEXT, "FECHAR");
  lv_obj_t *again = button(ui.page, W - 150, 4, 76, 30, [](lv_event_t *) { logScreenOpen(); });
  in(again, &gp_bold_13, C_TEXT, "ATUALIZAR");

  ui.area = box(ui.page, 6, 40, W - 12, H - 46);
  lv_obj_add_flag(ui.area, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(ui.area, LV_OBJ_FLAG_CLICKABLE);     // the finger scrolls it
  lv_obj_set_scroll_dir(ui.area, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(ui.area, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_set_style_pad_right(ui.area, 16, 0);          // the bar sits here, the text does not go under it
  ui.text = label(ui.area, &gp_text_15, C_TEXT);
  lv_obj_set_width(ui.text, W - 12 - 16 - 6);
  lv_label_set_long_mode(ui.text, LV_LABEL_LONG_WRAP);
}

void logScreenOpen() {
  clear();
  setText(ui.status, "pedindo ao kernel...");
  setText(ui.text, "");
  show(ui.page, true);
  logSend("#dmesg");
}
