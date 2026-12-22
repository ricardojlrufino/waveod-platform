#include "ui_shop.h"

#include <stdio.h>
#include <string.h>

#include "cover.h"
#include "net.h"
#include "pedal.h"
#include "ui_parts.h"
#include "ui_settings.h"

static constexpr int FILTER[] = {-1, 0, 1, 2, 4, 5, 7, 8, 9, 10};
static constexpr int FILTERS = sizeof FILTER / sizeof *FILTER;

static struct {
  lv_obj_t *shop, *status, *refresh, *refreshText, *list;
  struct { lv_obj_t *box, *text; } filter[FILTERS];
  lv_obj_t *item, *itemName, *itemBy, *itemDesc, *itemText, *itemCover, *itemPrice, *itemNote, *itemBar, *itemFill;
  lv_obj_t *install, *installText, *restart, *closeText;
  lv_obj_t *account, *accountText;
  lv_obj_t *login, *loginPaper, *loginQr, *loginStatus, *loginAgain;
  lv_obj_t *wifi, *wifiStatus, *networks;
  lv_obj_t *pass, *passTitle, *passText, *keys;
} ui;

static int filter = -1;
static bool refreshed;          // já buscou desde que ligou
static char chosenSsid[33];
static bool forBox;             // a tela do Wi-Fi escolhe a rede da box, não a do painel
static bool forShop;            // a tela do Wi-Fi foi aberta pela de efeitos: só então a rede busca a vitrine, e há conta do site
static bool boxSent;
static uint32_t boxAt;           // quando a box aceitou a rede: espera ela entrar (BOX_JOIN_MS); 0 = não espera
static constexpr uint32_t BOX_JOIN_MS = 25000;
static char boxOn[33];          // a rede em que a box está, a que a lista mostra
static char boxMsg[48];
static uint32_t shown = ~0u, shownEffects;
static VfxItem chosen;          // o efeito na tela de detalhe: cópia, que a lista pode ser trocada enquanto isso
static enum { NOTHING, WANTED, FETCHING, SENDING, STORED, RESTARTING } step;     // da instalação dele
static const char *problem = "";

// As miniaturas: cada uma leva uns 0,2 s para abrir. Uma por volta do programa, só das linhas à vista e com a lista
// parada; depois de aberta fica, para todos os filtros, enquanto a lista do site for a mesma.
static constexpr int THUMB_H = 48, COVER_H = 176;
static struct Row { lv_obj_t *image; int item; bool done; } *row;       // VFX_MAX de cada
static struct Thumb { Cover cover; bool tried; } *thumb;
static int rowCount;
static const VfxItem *thumbsOf;
static Cover big;
static uint32_t shownCovers;

static void thumbShow(Row &r) {
  const lv_image_dsc_t &image = thumb[r.item].cover.image;
  r.done = thumb[r.item].tried;
  if (!image.data) return;
  lv_image_set_src(r.image, &image);
}

static void thumbsPoll() {
  if (visible(ui.item) || lv_indev_get_state(lv_indev_get_next(nullptr)) == LV_INDEV_STATE_PRESSED || lv_obj_is_scrolling(ui.list)) return;
  const VfxItem *all;
  const int n = vfxList(&all);
  for (int i = 0; i < rowCount; i++) {
    Row &r = row[i];
    if (r.done || r.item >= n || !lv_obj_is_visible(r.image)) continue;
    coverLoad(&thumb[r.item].cover, all[r.item], THUMB_H);
    thumb[r.item].tried = true;
    thumbShow(r);
    return;
  }
}

static void bigShow() {
  const bool have = coverLoad(&big, chosen, COVER_H);
  if (have) lv_image_set_src(ui.itemCover, &big.image);
  show(ui.itemCover, have);
  if (have) lv_obj_set_pos(ui.itemCover, 440 - big.image.header.w, 54);
  const int w = have ? 412 - big.image.header.w : 430;
  lv_obj_set_width(ui.itemDesc, w);
  lv_obj_set_width(ui.itemText, w - 14);
}

static void listShow();
static void itemShow();
static void wifiOpen(bool box = false);
static void loginOpen();
static void itemClose();

static void closeOf(lv_event_t *e) { show((lv_obj_t *)lv_event_get_user_data(e), false); }

static void header(lv_obj_t *of, const char *title) {
  lv_obj_t *b = frame(of, 4, 2, 64, 40);
  lv_obj_set_style_bg_color(b, rgb(C_BORDER), LV_STATE_PRESSED);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, closeOf, LV_EVENT_CLICKED, of);
  chevron(b, 6, false);
  at(of, 84, 4, &gp_value_20, C_TEXT, title);
}

static lv_obj_t *scrolling(lv_obj_t *of, int x, int y, int w, int h) {
  lv_obj_t *o = box(of, x, y, w, h);
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_set_style_bg_color(o, rgb(C_OFF), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_SCROLLBAR);
  lv_obj_set_style_width(o, 3, LV_PART_SCROLLBAR);
  return o;
}

static void priceText(char *to, size_t n, float price) {
  if (price <= 0) snprintf(to, n, "Grátis");
  else snprintf(to, n, "R$ %d,%02d", (int)(price * 100 + 0.5f) / 100, (int)(price * 100 + 0.5f) % 100);
}

// ---- A vitrine -------------------------------------------------------------

static void onItem(lv_event_t *ev) {
  const VfxItem *all;
  const int n = vfxList(&all), i = (int)(intptr_t)lv_event_get_user_data(ev);
  char text[96];
  if (i >= n) return;
  const VfxItem &e = all[i];
  chosen = e;
  step = NOTHING;
  problem = "";
  setText(ui.itemName, e.name);
  snprintf(text, sizeof text, "%s, por %s", cat[e.menu].name, e.author);
  setText(ui.itemBy, text);
  setColor(ui.itemBy, cat[e.menu].color);
  setText(ui.itemText, e.desc[0] ? e.desc : "Sem descrição.");
  lv_obj_scroll_to_y(ui.itemDesc, 0, LV_ANIM_OFF);
  bigShow();
  char price[20];
  priceText(price, sizeof price, e.price);
  snprintf(text, sizeof text, "%s    DSP %d%%    v%d", price, e.dsp, e.version);
  setText(ui.itemPrice, text);
  itemShow();
  show(ui.item, true);
}

// ---- Instalar --------------------------------------------------------------
// O arquivo vem do site (net.cpp, com a conta), vai para a pedaleira (pedal.c) e aparece quando ela reinicia.

static uint32_t waitSince;                      // quando começou a esperar a box (no máximo 90 s: a conexão volta e a lista leva ~10 s)
static bool onBox;                              // era uma box ao começar: ao reconectar o painel esquece isso até a primeira resposta
static unsigned listsAtStart;                   // as leituras da lista antes do pedido: a nova é a que vale

static bool itemBusy() { return step == FETCHING || step == SENDING || step == RESTARTING; }

static void installNow() {
  if (itemBusy()) return;
  problem = "";
  if (netState() == NetState::Pictures) netCancel();    // as imagens que faltam ficam para a próxima
  if (!pedal.ready) {
    problem = "Conecte a pedaleira primeiro";
  } else if (!netSaved()[0]) {
    step = WANTED;
    wifiOpen();
  } else if (!netAccount()[0]) {
    step = WANTED;
    loginOpen();
  } else if (netState() != NetState::Idle) {
    step = WANTED;                              // ainda buscando a lista: começa quando ela acabar
  } else {
    step = FETCHING;
    netDownload(chosen);
  }
  itemShow();
}

static void itemShow() {
  const bool have = pedal_installed(chosen.menu, chosen.fxid);
  const bool converting = step == RESTARTING && onBox;     // a barra fica em 90% enquanto a box converte e em 95% enquanto o painel relê a lista
  const bool bar = step == SENDING || converting;
  const int shown = converting ? (pedal.job ? 90 : 95) : vfxNative() ? pedal.percent * 90 / 100 : pedal.percent;   // numa box, o envio vai até 90%
  const NetState s = netState();
  char text[96] = "";
  uint32_t color = C_OFF;
  if (step == FETCHING) snprintf(text, sizeof text, "%s", s == NetState::Joining ? "Conectando ao Wi-Fi..." : s == NetState::Checking ? "Entrando na conta..." : "Baixando o efeito...");
  else if (step == WANTED && s != NetState::Idle) snprintf(text, sizeof text, "Aguarde a busca terminar...");
  else if (step == SENDING) snprintf(text, sizeof text, "Enviando para a pedaleira: %d%%", shown);
  else if (step == STORED) snprintf(text, sizeof text, "%s", pedal.changed ? "Gravado. Reiniciar perde o preset não salvo" : "Gravado. Reinicie para usar"), color = pedal.changed ? C_CLIP : C_GOOD;
  else if (step == RESTARTING) snprintf(text, sizeof text, "%s", !onBox ? "Reiniciando a pedaleira..." : pedal.job ? "Convertendo o efeito..." : "Recarregando o efeito...");
  else if (problem[0]) snprintf(text, sizeof text, "%s", problem), color = C_CLIP;
  else if (have) snprintf(text, sizeof text, "Instalado na pedaleira"), color = C_GOOD;
  setText(ui.itemNote, text);
  setColor(ui.itemNote, color);
  show(ui.itemBar, bar);
  if (bar) lv_obj_set_width(ui.itemFill, 424 * shown / 100);
  show(ui.install, !itemBusy() && step != STORED);
  setText(ui.installText, have ? "REINSTALAR" : "INSTALAR");
  show(ui.restart, step == STORED);
  setColor(ui.closeText, itemBusy() ? C_DIM : C_TEXT);
}

static void installPoll() {
  static int logged = -1;
  static unsigned loggedLists;
  if (logged != step || loggedLists != pedal_lists_read()) {      // o caminho de uma instalação, para o log da box
    logged = step, loggedLists = pedal_lists_read();
    printf("Etapa %d: job %d, pronta %d, ligada %d, listas %u (inicio %u), erro '%s', %u ms\n", (int)step, (int)pedal.job, (int)pedal.ready, (int)pedal.linked, loggedLists, listsAtStart, pedal.error, (unsigned)(lv_tick_get() - waitSince));
  }
  static NetState was = NetState::Idle;
  static pedal_job job = JOB_NONE;
  static int percent;
  const NetState s = netState();
  const bool net = s != was, sent = pedal.job != job;
  if (step == WANTED && s == NetState::Idle && !visible(ui.login) && !visible(ui.wifi) && !visible(ui.pass)) {
    step = NOTHING;
    if (netSaved()[0] && netAccount()[0]) installNow();
    itemShow();
  } else if (step == FETCHING && s == NetState::Idle) {
    const uint8_t *box;
    const int n = netFile(&box);
    step = n ? SENDING : NOTHING;
    if (n) pedal_install(box, n);
    else problem = netError()[0] ? netError() : "Não consegui baixar o efeito";
    itemShow();
  }
  if (step == SENDING && !pedal.job) {
    problem = pedal.error;
    step = problem[0] ? NOTHING : STORED;
    if (step == STORED && vfxNative()) {        // a wavebox converte e lista o efeito no lugar, sem reiniciar: segue sozinho
      step = RESTARTING;
      waitSince = lv_tick_get(), listsAtStart = pedal_lists_read(), onBox = vfxNative();
      pedal_restart();
    }
    itemShow();
  } else if (step == RESTARTING && !pedal.job && (pedal.error[0] || (pedal.ready && (!onBox || pedal_lists_read() != listsAtStart)) || lv_tick_get() - waitSince > 90000)) {   // numa box, até a lista ser relida
    problem = pedal.error;
    step = NOTHING;
    itemShow();
  } else if (net || sent || percent != pedal.percent || shownEffects != pedal.effects) {
    itemShow();
  }
  if (shownEffects != pedal.effects && visible(ui.shop)) listShow();
  shownEffects = pedal.effects;
  was = s;
  job = pedal.job;
  percent = pedal.percent;
}

// ---- A conta: um código QR para o celular -----------------------------------

static void loginOpen() {
  netLogin();
  show(ui.loginPaper, false);
  show(ui.login, true);
  shown = ~0u;
}

static void loginShow() {
  static bool drawn;
  const NetState s = netState();
  const bool waiting = s == NetState::Waiting;
  if (waiting && !drawn) lv_qrcode_update(ui.loginQr, netLoginUrl(), strlen(netLoginUrl()));
  drawn = waiting;
  show(ui.loginPaper, waiting);
  show(ui.loginAgain, s == NetState::Idle);
  char text[120];
  if (s == NetState::Idle) snprintf(text, sizeof text, "%s", netError());
  else if (waiting) snprintf(text, sizeof text, "Esperando o celular...");
  else snprintf(text, sizeof text, "%s", s == NetState::Checking ? "Entrando na conta..." : "Conectando ao Wi-Fi...");
  setText(ui.loginStatus, text);
  setColor(ui.loginStatus, s == NetState::Idle ? C_CLIP : C_LABEL);
}

static void message(int y, const char *text) {
  lv_obj_t *l = at(ui.list, 0, y, &gp_bold_16, C_LABEL, text);
  lv_obj_set_width(l, 466);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}

static void listShow() {
  const VfxItem *all;
  const int n = vfxList(&all);
  int rows = 0;
  lv_obj_clean(ui.list);
  rowCount = 0;
  if (thumbsOf != all) {                        // outra lista: as posições mudaram
    for (int i = 0; i < VFX_MAX; i++) coverFree(&thumb[i].cover), thumb[i].tried = false;
    thumbsOf = all;
  }
  for (int i = 0; i < n; i++) {
    const VfxItem &e = all[i];
    if (filter >= 0 && e.menu != filter) continue;
    char text[32];
    lv_obj_t *o = button(ui.list, 0, rows++ * 58, 462, 54, onItem, i);
    setBorder(o, C_LINE);
    rect(o, 0, 8, 3, 36, cat[e.menu].color);
    Row &r = row[rowCount++];
    r = {lv_image_create(o), i, false};
    lv_obj_set_size(r.image, 36, THUMB_H);      // com tamanho antes da imagem: para saber se está à vista
    lv_image_set_inner_align(r.image, LV_IMAGE_ALIGN_CENTER);
    lv_obj_align(r.image, LV_ALIGN_LEFT_MID, 10, 0);
    if (thumb[i].tried) thumbShow(r);
    at(o, 56, 6, &gp_bold_16, C_TEXT, e.name);
    at(o, 56, 28, &gp_text_15, C_LABEL, e.author);
    const bool have = pedal_installed(e.menu, e.fxid);
    priceText(text, sizeof text, e.price);
    lv_obj_align(label(o, &gp_bold_16, have ? C_ACC : e.price > 0 ? C_TEXT : C_GOOD, have ? "Instalado" : text), LV_ALIGN_TOP_RIGHT, -12, 6);
    snprintf(text, sizeof text, "DSP %d%%", e.dsp);
    lv_obj_align(label(o, &gp_text_15, C_OFF, text), LV_ALIGN_TOP_RIGHT, -12, 28);
  }
  if (rows) return;
  if (n) {
    message(70, "Nenhum efeito deste tipo publicado ainda");
  } else if (vfxNative() && refreshed && netState() == NetState::Idle) {
    message(50, "Nenhum efeito do site tem versão para este equipamento ainda (vfx-arm64)");
  } else if (netState() != NetState::Idle) {
    message(70, "Buscando os efeitos...");
  } else if (!netSaved()[0]) {
    message(40, "Conecte ao Wi-Fi para ver os efeitos do site");
    lv_obj_t *b = button(ui.list, 133, 84, 200, 46, [](lv_event_t *) { wifiOpen(); });
    setBg(b, C_ACC);
    in(b, &gp_bold_16, C_TEXT, "ESCOLHER REDE");
  } else {
    message(70, "Toque em ATUALIZAR para buscar");
  }
}

static void setFilter(int menu) {
  filter = menu;
  for (int i = 0; i < FILTERS; i++) {
    const bool on = FILTER[i] == menu;
    const uint32_t color = FILTER[i] < 0 ? C_TEXT : cat[FILTER[i]].color;
    setBg(ui.filter[i].box, on ? color : C_BG);
    setBorder(ui.filter[i].box, on ? color : C_BORDER);
    setColor(ui.filter[i].text, on ? C_BG : C_LABEL);
  }
  lv_obj_scroll_to_y(ui.list, 0, LV_ANIM_OFF);
  listShow();
}

void shopOpen(int menu) {
  netHold();                                    // o rádio do painel só liga aqui (e no teste da rede)
  setFilter(menu);
  show(ui.shop, true);
  shown = ~0u;
  if (!refreshed && netSaved()[0]) netRefresh();        // a guardada já está na tela enquanto isso
}

// ---- Wi-Fi -----------------------------------------------------------------

static void networksShow();

// O teste da rede fica conectado uns segundos (Online): procurar ou fechar a tela não espera por ele.
static bool scanWanted;
static void scan() {
  scanWanted = netState() == NetState::Online;
  if (scanWanted) netCancel();
  else netScan();
}

static void wifiOpen(bool box) {
  forBox = box;
  forShop = !box && visible(ui.shop);
  boxSent = false;
  boxAt = 0;
  boxMsg[0] = 0;
  if (!settingsBoxWifi(boxOn, sizeof boxOn)) boxOn[0] = 0;
  setText(lv_obj_get_child(ui.wifi, 1), box ? "Wi-Fi da box" : "Wi-Fi do painel");
  show(ui.account, forShop);
  show(ui.wifi, true);
  networksShow();                               // a lista de antes, enquanto procura
  scan();
  shown = ~0u;
}

void shopWifi() { wifiOpen(false); }
void shopWifiBox() { wifiOpen(true); }

// A box disse sim ao pedido, mas entrar na rede leva uns segundos: só está conectada quando os ajustes dela o dizem.
static void boxPoll() {
  char on[33];
  if (!settingsBoxWifi(on, sizeof on)) on[0] = 0;
  if (boxAt && !strcmp(on, chosenSsid)) {
    boxAt = 0;
    snprintf(boxMsg, sizeof boxMsg, "A box conectou");
  } else if (boxAt && lv_tick_elaps(boxAt) > BOX_JOIN_MS) {
    boxAt = 0;
    snprintf(boxMsg, sizeof boxMsg, "Não conectou: veja a senha");
  } else if (!strcmp(on, boxOn)) {
    return;
  }
  strcpy(boxOn, on);
  networksShow();
  shown = ~0u;
}

static void hex(char *to, const char *from) {
  for (; *from; from++, to += 2) snprintf(to, 3, "%02x", (unsigned char)*from);
  *to = 0;
}

static void sendToBox(const char *pass) {
  char cmd[5 + 64 + 1 + 128 + 1];
  strcpy(cmd, "join ");
  hex(cmd + 5, chosenSsid);
  strcat(cmd, " ");
  char word[64];
  lv_strlcpy(word, pass, sizeof word);        // o WPA tem até 63 letras
  hex(cmd + strlen(cmd), word);
  if (!pass[0]) strcat(cmd, "-");              // senha vazia = rede aberta
  boxSent = true;
  boxAt = 0;
  snprintf(boxMsg, sizeof boxMsg, "Enviado à box...");
  shown = ~0u;
  wifiSend(cmd);
}

void shopWifiLine(const char *line) {
  if (!boxSent) return;
  boxSent = false;
  if (strstr(line, "|ok=1")) {
    snprintf(boxMsg, sizeof boxMsg, "A box está conectando...");
    boxAt = lv_tick_get() | 1;
  } else if (const char *e = strstr(line, "|err=")) {
    snprintf(boxMsg, sizeof boxMsg, "%.*s", (int)strcspn(e + 5, "|\r\n"), e + 5);
  } else {
    snprintf(boxMsg, sizeof boxMsg, "A box não conectou");
  }
  shown = ~0u;
}

static void networksShow() {
  const NetNetwork *w;
  const int n = netNetworks(&w);
  char linked[33], ip[16];
  int rssi;
  if (forBox) strcpy(linked, boxOn);
  else netLink(linked, &rssi, ip);
  lv_obj_clean(ui.networks);
  for (int i = 0; i < n; i++) {
    const bool on = linked[0] && !strcmp(w[i].ssid, linked);
    const bool saved = !forBox && !strcmp(w[i].ssid, netSaved());      // a guardada é a do painel
    const int checked = saved ? netChecked() : 0;
    lv_obj_t *o = button(ui.networks, 0, i * 50, 462, 46, [](lv_event_t *e) {
      const NetNetwork *w;
      const int n = netNetworks(&w), i = (int)(intptr_t)lv_event_get_user_data(e);
      if (i >= n || netState() != NetState::Idle) return;
      lv_strlcpy(chosenSsid, w[i].ssid, sizeof chosenSsid);
      if (forBox && !strcmp(chosenSsid, boxOn)) return;                       // já está nela
      char on[33], ip[16];
      int rssi;
      if (!forBox && !forShop && netLink(on, &rssi, ip) && !strcmp(on, chosenSsid)) return;      // o painel já está nela
      if (!forBox && !strcmp(chosenSsid, netSaved()) && netChecked() >= 0) {  // a senha já está guardada
        if (forShop) netRefresh();
        else netTest();
        return;
      }
      if (w[i].open && forBox) {
        sendToBox("");
        return;
      }
      if (w[i].open) {
        netJoin(chosenSsid, "", forShop);
        return;
      }
      setText(ui.passTitle, chosenSsid);
      lv_textarea_set_text(ui.passText, "");
      lv_keyboard_set_mode(ui.keys, LV_KEYBOARD_MODE_TEXT_LOWER);
      show(ui.pass, true);
    }, i);
    setBorder(o, on ? C_GOOD : saved ? C_ACC : C_LINE);
    lv_obj_t *l = label(o, &gp_bold_16, C_TEXT, w[i].ssid);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 14, 0);
    l = label(o, &gp_text_15, on ? C_GOOD : checked < 0 ? C_CLIP : checked > 0 ? C_TEXT : C_OFF,
              on ? "conectada" : checked < 0 ? "falhou: toque para a senha" : checked > 0 && !netKeeps() ? "funcionando, em espera"
              : saved ? "senha guardada: toque para conectar" : w[i].open ? "aberta" : w[i].rssi > -60 ? "forte" : w[i].rssi > -75 ? "média" : "fraca");
    lv_obj_align(l, LV_ALIGN_RIGHT_MID, -14, 0);
  }
}

static void onKeys(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY) {
    const char *typed = lv_textarea_get_text(ui.passText);
    if (strlen(typed) < 8) {                    // o WPA não aceita menos
      setText(ui.passTitle, "A senha tem pelo menos 8 letras");
      return;
    }
    if (forBox) sendToBox(typed);
    else netJoin(chosenSsid, typed, forShop);
    lv_textarea_set_text(ui.passText, "");
    show(ui.pass, false);
  } else if (code == LV_EVENT_CANCEL) {
    lv_textarea_set_text(ui.passText, "");
    show(ui.pass, false);
  }
}

// ----------------------------------------------------------------------------

static void itemClose() {
  if (itemBusy()) return;                       // o resultado sai aqui
  if (step == WANTED) step = NOTHING;
  show(ui.item, false);
}

void shopCreate() {
  thumb = (Thumb *)lv_malloc_zeroed(VFX_MAX * sizeof *thumb);
  row = (Row *)lv_malloc_zeroed(VFX_MAX * sizeof *row);
  ui.shop = layer();
  header(ui.shop, "Efeitos VFX");
  ui.status = at(ui.shop, 84, 26, &gp_text_15, C_OFF);
  lv_obj_t *b = button(ui.shop, 286, 2, 72, 40, [](lv_event_t *) { wifiOpen(); });
  in(b, &gp_bold_16, C_LABEL, "WI-FI");
  ui.refresh = button(ui.shop, 364, 2, 112, 40, [](lv_event_t *) {
    if (netSaved()[0]) netRefresh();
    else wifiOpen();
  });
  ui.refreshText = in(ui.refresh, &gp_bold_16, C_TEXT, "ATUALIZAR");
  for (int i = 0; i < FILTERS; i++) {
    ui.filter[i].box = button(ui.shop, 5 + i * 47, 47, 44, 34, [](lv_event_t *e) { setFilter(FILTER[(int)(intptr_t)lv_event_get_user_data(e)]); }, i);
    lv_obj_set_ext_click_area(ui.filter[i].box, 3);
    ui.filter[i].text = in(ui.filter[i].box, &gp_bold_13, C_LABEL, FILTER[i] < 0 ? "TODOS" : cat[FILTER[i]].tab);
  }
  ui.list = scrolling(ui.shop, 8, 87, 468, H - 87);

  ui.item = layer();
  lv_obj_set_style_bg_color(ui.item, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(ui.item, LV_OPA_60, 0);
  lv_obj_add_event_cb(ui.item, [](lv_event_t *) { itemClose(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *c = frame(ui.item, 12, 10, 456, 300, C_DIM, 8);
  lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
  ui.itemName = at(c, 16, 12, &gp_title_27, C_TEXT);
  lv_label_set_long_mode(ui.itemName, LV_LABEL_LONG_DOT);
  lv_obj_set_size(ui.itemName, 350, 32);
  ui.itemBy = at(c, 17, 46, &gp_bold_16, C_LABEL);
  b = button(c, 374, 10, 72, 40, [](lv_event_t *) { itemClose(); });
  ui.closeText = in(b, &gp_bold_16, C_TEXT, "FECHAR");
  rect(c, 16, 72, 290, 1, C_LINE);
  ui.itemCover = lv_image_create(c);
  ui.itemDesc = scrolling(c, 16, 80, 430, 150);
  ui.itemText = label(ui.itemDesc, &gp_text_15, C_TEXT);
  lv_obj_set_width(ui.itemText, 416);
  rect(c, 16, 236, 424, 1, C_LINE);
  ui.itemPrice = at(c, 17, 240, &gp_bold_16, C_TEXT);
  ui.itemNote = at(c, 17, 264, &gp_text_15, C_OFF);
  lv_obj_set_size(ui.itemNote, 272, 34);
  lv_label_set_long_mode(ui.itemNote, LV_LABEL_LONG_WRAP);
  ui.install = button(c, 304, 243, 140, 46, [](lv_event_t *) { installNow(); });
  setBg(ui.install, C_ACC);
  setBorder(ui.install, C_ACC);
  ui.installText = in(ui.install, &gp_bold_16, C_TEXT, "INSTALAR");
  ui.restart = button(c, 304, 243, 140, 46, [](lv_event_t *) {
    step = RESTARTING;
      waitSince = lv_tick_get(), listsAtStart = pedal_lists_read(), onBox = vfxNative();
    pedal_restart();
    itemShow();
  });
  setBg(ui.restart, C_ACC);
  setBorder(ui.restart, C_ACC);
  in(ui.restart, &gp_bold_16, C_TEXT, "REINICIAR");
  ui.itemBar = rect(c, 16, 233, 424, 4, C_TRACK);
  ui.itemFill = rect(ui.itemBar, 0, 0, 0, 4, C_ACC);

  ui.wifi = layer();
  header(ui.wifi, "Wi-Fi");
  lv_obj_add_event_cb(lv_obj_get_child(ui.wifi, 0), [](lv_event_t *) { if (netState() == NetState::Online) netCancel(); }, LV_EVENT_CLICKED, nullptr);
  ui.wifiStatus = at(ui.wifi, 84, 26, &gp_text_15, C_OFF);
  lv_label_set_long_mode(ui.wifiStatus, LV_LABEL_LONG_DOT);
  lv_obj_set_size(ui.wifiStatus, 182, 18);
  b = button(ui.wifi, 364, 2, 112, 40, [](lv_event_t *) { scan(); });
  in(b, &gp_bold_16, C_TEXT, "PROCURAR");
  ui.account = button(ui.wifi, 270, 2, 88, 40, [](lv_event_t *) {
    if (netState() != NetState::Idle) return;
    if (netAccount()[0]) netLogout();
    else if (netSaved()[0]) loginOpen();
  });
  ui.accountText = in(ui.account, &gp_bold_16, C_LABEL);
  rect(ui.wifi, 0, 46, W, 1, C_LINE);
  ui.networks = scrolling(ui.wifi, 8, 52, 468, H - 52);

  ui.login = layer();
  header(ui.login, "Entrar na conta do site");
  lv_obj_add_event_cb(lv_obj_get_child(ui.login, 0), [](lv_event_t *) { netCancel(); step = NOTHING; itemShow(); }, LV_EVENT_CLICKED, nullptr);
  ui.loginPaper = rect(ui.login, 12, 56, 252, 252, 0xFFFFFF);         // a margem branca faz parte do código
  ui.loginQr = lv_qrcode_create(ui.loginPaper);
  lv_qrcode_set_size(ui.loginQr, 228);
  lv_qrcode_set_dark_color(ui.loginQr, lv_color_black());
  lv_qrcode_set_light_color(ui.loginQr, lv_color_white());
  lv_obj_center(ui.loginQr);
  lv_obj_t *how = at(ui.login, 280, 60, &gp_text_15, C_TEXT,
                     "1. Ponha o celular na mesma rede Wi-Fi.\n\n2. Leia o código com a câmera.\n\n3. Entre com a sua conta e confirme.");
  lv_obj_set_width(how, 190);
  ui.loginStatus = at(ui.login, 280, 222, &gp_text_15, C_LABEL);
  lv_obj_set_width(ui.loginStatus, 190);
  ui.loginAgain = button(ui.login, 280, 264, 188, 44, [](lv_event_t *) { loginOpen(); });
  in(ui.loginAgain, &gp_bold_16, C_TEXT, "NOVO CÓDIGO");

  ui.pass = layer();
  header(ui.pass, "Senha do Wi-Fi");
  ui.passTitle = at(ui.pass, 84, 26, &gp_text_15, C_LABEL);
  ui.passText = lv_textarea_create(ui.pass);
  lv_textarea_set_one_line(ui.passText, true);
  lv_textarea_set_max_length(ui.passText, 63);
  lv_obj_set_style_text_font(ui.passText, &gp_value_20, 0);
  lv_obj_set_pos(ui.passText, 8, 50);
  lv_obj_set_width(ui.passText, 464);
  lv_obj_add_state(ui.passText, LV_STATE_FOCUSED);      // o cursor
  ui.keys = lv_keyboard_create(ui.pass);
  lv_obj_set_style_text_font(ui.keys, &lv_font_montserrat_20, 0);
  lv_obj_set_size(ui.keys, W, 216);
  lv_obj_align(ui.keys, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_keyboard_set_textarea(ui.keys, ui.passText);
  lv_obj_add_event_cb(ui.keys, onKeys, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(ui.keys, onKeys, LV_EVENT_CANCEL, nullptr);
}

void shopShow() {
  static NetState was = NetState::Idle;
  if (!visible(ui.shop) && !visible(ui.wifi)) return;
  installPoll();
  if (forBox && visible(ui.wifi)) boxPoll();
  if (scanWanted && netState() == NetState::Idle) scan();
  if (shownCovers != netCovers()) {             // chegou mais uma: as linhas sem imagem tentam de novo
    shownCovers = netCovers();
    for (int i = 0; i < VFX_MAX; i++) thumb[i].tried = thumb[i].cover.pixels;
    for (int i = 0; i < rowCount; i++) row[i].done = thumb[row[i].item].tried;
    if (visible(ui.item) && !big.pixels) bigShow();
  }
  thumbsPoll();
  if (shown == netRevision()) return;
  shown = netRevision();
  const NetState s = netState();
  const VfxItem *all;
  const int n = vfxList(&all);
  char text[96];
  if (was == NetState::Loading && (s == NetState::Pictures || (s == NetState::Idle && !netError()[0]))) {
    refreshed = true;
    if (forShop) show(ui.wifi, false);          // conectou e buscou: de volta à vitrine
  }
  if (visible(ui.login)) {
    if (was == NetState::Checking && s == NetState::Idle && !netError()[0] && netAccount()[0]) {
      show(ui.login, false);
      if (step == WANTED) show(ui.wifi, false);
    }
    loginShow();
  }
  setText(ui.accountText, netAccount()[0] ? "SAIR" : "ENTRAR");
  const char *doing = s == NetState::Joining ? "Conectando ao Wi-Fi..." : s == NetState::Loading ? "Buscando no site..." : s == NetState::Pictures ? "Buscando as imagens..."
                      : s == NetState::Scanning ? "Procurando redes..." : s == NetState::Online ? "Conectado" : s != NetState::Idle ? "Ocupado..." : nullptr;
  if (doing) snprintf(text, sizeof text, "%s", doing);
  else if (netError()[0]) snprintf(text, sizeof text, "%s", netError());
  else if (n) snprintf(text, sizeof text, "%d efeitos, em %s", n, vfxWhen());
  else text[0] = 0;
  setText(ui.status, text);
  setColor(ui.status, !doing && netError()[0] ? C_CLIP : C_OFF);
  if (!doing && !netError()[0]) {
    char on[33], ip[16];
    int rssi;
    if (!forShop && netLink(on, &rssi, ip)) snprintf(text, sizeof text, "Conectado: %s", ip);
    else if (netChecked() > 0 && !forShop && !netKeeps()) snprintf(text, sizeof text, "Conectou: a rede funciona");
    else if (forShop && netAccount()[0]) snprintf(text, sizeof text, "Conta: %s", netAccount());
    else snprintf(text, sizeof text, "Toque na sua rede");
  }
  if (s == NetState::Online) {
    char on[33], ip[16];
    int rssi;
    if (netLink(on, &rssi, ip)) snprintf(text, sizeof text, "Conectado: %s", ip);
  }
  if (forBox && !doing) snprintf(text, sizeof text, "%s", boxMsg[0] ? boxMsg : boxOn[0] ? "A box está conectada" : "Escolha a rede da box");
  setText(ui.wifiStatus, text);
  setColor(ui.wifiStatus, s == NetState::Online || !strncmp(text, "Conectado: ", 11) ? C_GOOD : !doing && !forBox && netError()[0] ? C_CLIP : C_OFF);
  setColor(ui.refreshText, doing ? C_DIM : C_TEXT);
  static bool linkWas;                          // a conexão que fica: caiu ou voltou sem ninguém pedir
  if (s == NetState::Idle && was == s && linkWas != netUp()) networksShow();
  linkWas = netUp();
  if (s != was && (was != NetState::Pictures || (s == NetState::Idle && !n)) &&
      (s == NetState::Idle || was == NetState::Idle || s == NetState::Pictures || s == NetState::Online)) {
    listShow();
    networksShow();
  }
  was = s;
}
