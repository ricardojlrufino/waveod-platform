// A edição da cadeia de efeitos da GP-150 (waveod) numa tela de toque, por BLE.
#include <Arduino.h>
#include <lvgl.h>

#include "box.h"
#include "ui_box.h"
#include "ui_settings.h"
#include "ui_shop.h"
#include "ui_vnc.h"
#include "ui_log.h"

#include "ble.h"
#include "display.h"
#include "net.h"
#include "pedal.h"
#include "ui.h"

static constexpr int W = 480, H = 320;

#ifdef PEDAL_UART
int uartText();
static constexpr uint32_t BAUD = 921600;
static constexpr size_t RX_BUFFER = 16384;
#else
static constexpr uint32_t BAUD = 115200;
static constexpr size_t RX_BUFFER = 4096;
#endif

static Display lcd;
alignas(4) static uint16_t drawBuf[W * 32];  // sem isto o LVGL trava calado na partida

static void flushCb(lv_display_t *disp, const lv_area_t *a, uint8_t *px) {
  const int w = lv_area_get_width(a), h = lv_area_get_height(a);
  lcd.startWrite();
  lcd.setAddrWindow(a->x1, a->y1, w, h);
  lcd.writePixels((lgfx::rgb565_t *)px, w * h);
  lcd.endWrite();
  lv_display_flush_ready(disp);
}

static void touchCb(lv_indev_t *, lv_indev_data_t *data) {
  uint16_t x, y;
  if (lcd.getTouch(&x, &y)) {
    data->point.x = x;
    data->point.y = y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

// Os ajustes da box: um pedido do painel é uma linha "#cfg ..." fora dos quadros (src/platform/linux/settings.c).
void settingsSend(const char *command) { Serial.printf("\n#cfg %s\n", command); }
void wifiSend(const char *command) { Serial.printf("\n#wifi %s\n", command); }
void vncSend(const char *command) { Serial.printf("\n#vnc %s\n", command); }
void logSend(const char *command) { Serial.printf("\n%s\n", command); }
void settingsRestartPanel() { delay(200), ESP.restart(); }

void setup() {
  Serial.setRxBufferSize(RX_BUFFER);
  Serial.begin(BAUD);
  lcd.init();
  lcd.setRotation(3);  // paisagem, girada 180 graus (1 = a posição anterior); o touch acompanha
  lcd.setBrightness(200);

  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return millis(); });
  lv_display_t *disp = lv_display_create(W, H);
  lv_display_set_flush_cb(disp, flushCb);
  lv_display_set_buffers(disp, drawBuf, nullptr, sizeof(drawBuf), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touchCb);

  netBegin();
  static constexpr int EFFECTS = 220 * 1024;    // 150 efeitos, com os seus parâmetros
  pedal_memory(ps_malloc(EFFECTS), EFFECTS);
  uiCreate();
  bleBegin();
}

// Para testar de longe, pela serial: "box" abre a tela da wavebox; nela, "ligar", "parar", "vol 0.2" e "eco"; "fechar" volta.
static void remote(bool ready) {
  static char line[4096];                        // as respostas da box pelo cabo são longas
  static size_t n;
  static bool open;
  static uint32_t last;
#ifdef PEDAL_UART
  for (int got; (got = uartText()) >= 0;) {
    const char c = got;
#else
  while (Serial.available()) {
    const char c = Serial.read();
#endif
    if (c != '\n') {
      if (n < sizeof line - 1 && c != '\r') line[n++] = c;
      continue;
    }
    line[n] = 0;
    n = 0;
    if (line[0] == '@') boxSerialLine(line);
    else if (!strncmp(line, "!cpu ", 5)) uiCpu(strtoul(line + 5, nullptr, 10));
    else if (!strncmp(line, "!sys ", 5)) {
      unsigned cpu, mem;
      if (sscanf(line + 5, "%u %u", &cpu, &mem) == 2) uiSys(cpu, mem);
    }
    else if (!strncmp(line, "!lanes ", 7)) pedal_lanes(atoi(line + 7));
    else if (!strncmp(line, "!log ", 5)) logLine(line + 5);
    else if (!strncmp(line, "!xruns ", 7)) uiXruns(strtoul(line + 7, nullptr, 10));
    else if (!strncmp(line, "!audio ", 7)) {
      int plugging = 0, up = 1;
      if (sscanf(line + 7, "%d %d", &plugging, &up) >= 1) uiAudio(plugging, up);
    }
    else if (!strncmp(line, "!cfg|", 5)) settingsLine(line);
    else if (!strncmp(line, "!vnc|", 5)) { if (VNC_ON) vncScreenLine(line); }
    else if (!strncmp(line, "!wifi|", 6)) shopWifiLine(line);
    else if (!strcmp(line, "box")) boxScreenOpen(), open = true;
    else if (!strcmp(line, "ligar") && open) boxPower(true);
    else if (!strcmp(line, "parar") && open) boxPower(false);
    else if (!strncmp(line, "vol ", 4) && open) boxSet("gain", -1, atof(line + 4));
    else if (!strcmp(line, "fechar")) boxScreenClose(), open = false;
    else if (!strcmp(line, "eco") && open) {
      static BoxView v;
      boxRead(&v);
      boxSet("gain", -1, v.gain);
    } else if (!strcmp(line, "info"))
      Serial.printf("info: pedal %d, preset %d, AMP 0x%08x, memoria %u (min %u)\n", ready, pedal.preset + 1, (unsigned)pedal.id[4],
                    ESP.getFreeHeap(), ESP.getMinFreeHeap());
  }
  if (open && millis() - last > 2000) {
    static BoxView v;
    last = millis();
    boxRead(&v);
    Serial.printf("tela: link %d ssid '%s' ativo %d tocando %d xruns %d cpu %d%% modelos %d A %d B %d ganho %.2f erro '%s' mem %u\n",
                  (int)v.link, v.ssid, v.active, v.playing, v.xruns, v.cpu, v.nmodels, v.amp[0].model, v.amp[1].model, v.gain,
                  v.error, ESP.getFreeHeap());
  }
}

void loop() {
  static bool wasReady;
  uint8_t packet[200];
  const BleState s = bleState();
  pedal_linked(s == BleState::Connected, millis());
  for (int n; (n = bleReceive(packet, sizeof packet)) > 0;) pedal_packet(packet, n);
  pedal_poll(millis(), bleSend);
  if (pedal.redial) {
    pedal.redial = 0;
    Serial.println("BLE: ela não responde, conecto de novo");
    bleRedial();
  }
  netPoll();
  remote(pedal.ready);
  if (wasReady != (bool)pedal.ready) {
    wasReady = pedal.ready;
    if (wasReady) Serial.printf("Preset %d lido; memoria livre %u, minima %u\n", pedal.preset + 1, ESP.getFreeHeap(), ESP.getMinFreeHeap());
  }
  static uint32_t effectsSeen;
  if (pedal.ready && effectsSeen != pedal.effects) {
    effectsSeen = pedal.effects;
    Serial.printf("Efeitos lidos da box: PRE %d, DST %d, AMP %d, DLY %d, RVB %d\n", pedal_effects(0), pedal_effects(2), pedal_effects(4), pedal_effects(9), pedal_effects(10));
  }
  uiShow(s == BleState::Connected ? 0 : s == BleState::Connecting ? 2 : 1, millis());
  lv_timer_handler();
  delay(3);
}
