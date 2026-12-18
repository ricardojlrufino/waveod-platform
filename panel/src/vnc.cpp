#include "vnc.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>

static constexpr int QUEUE = 48;
static constexpr uint32_t JOIN_MS = 12000, TRY_MS = 3000, STALL_MS = 15000;

struct Event { uint8_t type; uint8_t buttons; uint16_t x, y; uint32_t key; };   // type: 5 ponteiro, 4 tecla (buttons = baixo/cima)

static QueueHandle_t events;
static TaskHandle_t task;
static volatile bool stopping, running;
static volatile VncState state = VncState::Off;
static volatile uint32_t revision;
static char *text;                               // error (48) e ips (96), na PSRAM: a RAM interna está no limite
#define error text
#define ips (text + 48)
static char noText[1];
static uint16_t port;
static uint16_t *frame;                          // fw * fh
static volatile int fw, fh;

static void fail(const char *why) {
  if (text) strlcpy(error, why, 48);
  state = VncState::Failed;
}

// ---- A conexão --------------------------------------------------------------

static bool readn(WiFiClient &c, void *to, size_t n) {
  uint8_t *p = (uint8_t *)to;
  uint32_t t0 = millis();
  while (n) {
    if (stopping || !c.connected()) return false;
    const int got = c.available() ? c.read(p, n) : 0;
    if (got > 0) {
      p += got;
      n -= got;
      t0 = millis();
    } else if (millis() - t0 > STALL_MS) {
      return false;
    } else {
      vTaskDelay(1);
    }
  }
  return true;
}

static bool skip(WiFiClient &c, size_t n) {
  uint8_t junk[64];
  while (n) {
    const size_t k = n < sizeof junk ? n : sizeof junk;
    if (!readn(c, junk, k)) return false;
    n -= k;
  }
  return true;
}

static uint16_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool wifiUp() {
  if (WiFi.status() == WL_CONNECTED) return true;
  char ssid[33] = "", password[65] = "";
  Preferences p;
  if (p.begin("wifi", true)) {                    // a rede guardada pela tela do Wi-Fi
    p.getString("ssid", ssid, sizeof ssid);
    p.getString("password", password, sizeof password);
    p.end();
  }
  if (!ssid[0]) return fail("sem Wi-Fi guardado"), false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password[0] ? password : nullptr);
  for (const uint32_t t0 = millis(); !stopping && millis() - t0 < JOIN_MS; vTaskDelay(pdMS_TO_TICKS(100)))
    if (WiFi.status() == WL_CONNECTED) return true;
  return fail("Wi-Fi não conectou"), false;
}

static bool dial(WiFiClient &c) {
  char list[96];
  strlcpy(list, ips, sizeof list);
  for (char *save, *ip = strtok_r(list, ",", &save); ip && !stopping; ip = strtok_r(nullptr, ",", &save))
    if (c.connect(ip, port, TRY_MS)) return true;
  return false;
}

static bool handshake(WiFiClient &c, int *w, int *h) {
  char version[13] = {0};
  if (!readn(c, version, 12) || strncmp(version, "RFB 003.", 8)) return fail("não é um servidor VNC"), false;
  const int minor = atoi(version + 8);
  c.write((const uint8_t *)"RFB 003.008\n", 12);
  if (minor >= 7) {
    uint8_t n;
    if (!readn(c, &n, 1)) return false;
    if (!n) return fail("o servidor recusou"), false;
    uint8_t types[16];
    if (n > sizeof types || !readn(c, types, n)) return false;
    bool none = false;
    for (int i = 0; i < n; i++) none |= types[i] == 1;
    if (!none) return fail("pede senha"), false;
    const uint8_t pick = 1;
    c.write(&pick, 1);
  } else {                                        // 3.3: o servidor escolhe
    uint8_t t[4];
    if (!readn(c, t, 4)) return false;
    if (be32(t) != 1) return fail("pede senha"), false;
  }
  if (minor >= 8 || minor == 7) {
    uint8_t r[4];
    if (minor >= 8 && (!readn(c, r, 4) || be32(r))) return fail("segurança recusada"), false;
  }
  const uint8_t shared = 1;
  c.write(&shared, 1);
  uint8_t init[24];
  if (!readn(c, init, 24)) return false;
  *w = be16(init);
  *h = be16(init + 2);
  const uint32_t name = be32(init + 20);
  if (!skip(c, name)) return false;
  if (*w < 16 || *h < 16 || (size_t)*w * *h > 800 * 600) return fail("tela grande demais"), false;
  return true;
}

static void sendFormat(WiFiClient &c) {
  // RGB565 como o LVGL guarda: 16 bits, little-endian, R 5 em 11, G 6 em 5, B 5 em 0
  static const uint8_t pf[20] = {0, 0, 0, 0, 16, 16, 0, 1, 0, 31, 0, 63, 0, 31, 11, 5, 0, 0, 0, 0};
  c.write(pf, sizeof pf);
  static const uint8_t enc[12] = {2, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0};     // CopyRect, Raw
  c.write(enc, sizeof enc);
}

static void request(WiFiClient &c, bool incremental) {
  const uint8_t m[10] = {3, (uint8_t)incremental, 0, 0, 0, 0, (uint8_t)(fw >> 8), (uint8_t)fw, (uint8_t)(fh >> 8), (uint8_t)fh};
  c.write(m, sizeof m);
}

static void flush(WiFiClient &c) {
  Event e;
  while (xQueueReceive(events, &e, 0) == pdTRUE) {
    if (e.type == 5) {
      const uint8_t m[6] = {5, e.buttons, (uint8_t)(e.x >> 8), (uint8_t)e.x, (uint8_t)(e.y >> 8), (uint8_t)e.y};
      c.write(m, sizeof m);
    } else {
      const uint8_t m[8] = {4, e.buttons, 0, 0, (uint8_t)(e.key >> 24), (uint8_t)(e.key >> 16), (uint8_t)(e.key >> 8), (uint8_t)e.key};
      c.write(m, sizeof m);
    }
  }
}

// Uma FramebufferUpdate. false = a conexão caiu ou veio algo que não pedi.
static bool update(WiFiClient &c) {
  uint8_t head[3];
  if (!readn(c, head, 3)) return false;
  for (int n = be16(head + 1); n > 0; n--) {
    uint8_t r[12];
    if (!readn(c, r, 12)) return false;
    const int x = be16(r), y = be16(r + 2), w = be16(r + 4), h = be16(r + 6);
    const int32_t enc = (int32_t)be32(r + 8);
    if (enc == 0) {                               // Raw: linha a linha para dentro da tela, o que passa da borda é descartado
      for (int row = 0; row < h; row++) {
        const int yy = y + row;
        if (yy >= fh || x >= fw) {
          if (!skip(c, w * 2)) return false;
          continue;
        }
        const int keep = x + w <= fw ? w : fw - x;
        if (!readn(c, frame + (size_t)yy * fw + x, keep * 2)) return false;
        if (keep < w && !skip(c, (w - keep) * 2)) return false;
      }
    } else if (enc == 1) {                        // CopyRect: a rolagem
      uint8_t s[4];
      if (!readn(c, s, 4)) return false;
      const int sx = be16(s), sy = be16(s + 2);
      if (sx + w > fw || x + w > fw || sy + h > fh || y + h > fh) return fail("CopyRect fora da tela"), false;
      if (sy >= y) for (int row = 0; row < h; row++) memmove(frame + (size_t)(y + row) * fw + x, frame + (size_t)(sy + row) * fw + sx, w * 2);
      else for (int row = h - 1; row >= 0; row--) memmove(frame + (size_t)(y + row) * fw + x, frame + (size_t)(sy + row) * fw + sx, w * 2);
    } else {
      return fail("codificação desconhecida"), false;
    }
  }
  revision = revision + 1;
  return true;
}

static void session() {
  if (!wifiUp()) return;
  WiFiClient c;
  c.setNoDelay(true);
  if (!dial(c)) return fail(stopping ? "" : "não achei a box"), void();
  int w, h;
  if (!handshake(c, &w, &h)) return;
  frame = (uint16_t *)ps_malloc((size_t)w * h * 2);
  if (!frame) return fail("sem memória"), void();
  memset(frame, 0, (size_t)w * h * 2);
  fw = w;
  fh = h;
  sendFormat(c);
  request(c, false);
  state = VncState::On;
  uint8_t type;
  while (!stopping && c.connected()) {
    flush(c);
    if (!c.available()) {
      vTaskDelay(1);
      continue;
    }
    if (!readn(c, &type, 1)) break;
    if (type == 0) {
      if (!update(c)) break;
      request(c, true);
    } else if (type == 2) {                       // Bell
    } else if (type == 3) {                       // ServerCutText: o texto não é usado
      uint8_t t[7];
      if (!readn(c, t, 7) || !skip(c, be32(t + 3))) break;
    } else if (type == 1) {                       // cores indexadas: não pedi
      return fail("paleta"), void();
    } else {
      return fail("mensagem desconhecida"), void();
    }
  }
  if (state == VncState::On && !stopping) fail("a conexão caiu");
}

static void run(void *) {
  session();
  if (state != VncState::Failed) state = VncState::Off;
  running = false;                                // o quadro fica até vncStart/vncStop: a tela pode estar desenhando dele
  task = nullptr;
  vTaskDelete(nullptr);
}

// ---- Para a tela ------------------------------------------------------------

void vncStart(const char *list, uint16_t p) {
  if (running) return;
  if (!text) text = (char *)ps_malloc(144);
  if (!text) return;
  if (!events) events = xQueueCreate(QUEUE, sizeof(Event));
  xQueueReset(events);
  free(frame);
  frame = nullptr;
  fw = fh = 0;
  strlcpy(ips, list, 96);
  port = p;
  error[0] = 0;
  stopping = false;
  running = true;
  state = VncState::Connecting;
  revision = revision + 1;
  xTaskCreatePinnedToCore(run, "vnc", 6144, nullptr, 1, &task, 0);
}

void vncStop() {
  stopping = true;
  for (int i = 0; i < 200 && running; i++) delay(10);
  if (!running) free(frame), frame = nullptr, fw = fh = 0;
}

VncState vncState() { return state; }
const char *vncError() { return text ? error : noText; }
uint32_t vncRevision() { return revision; }

const uint16_t *vncFrame(int *w, int *h) {
  if (state != VncState::On || !frame) return nullptr;
  *w = fw;
  *h = fh;
  return frame;
}

void vncPointer(int x, int y, int buttons) {
  if (state != VncState::On) return;
  Event e = {5, (uint8_t)buttons, (uint16_t)x, (uint16_t)y, 0};
  if (buttons || uxQueueSpacesAvailable(events) > 8) xQueueSend(events, &e, 0);     // o movimento cede lugar aos cliques
}

void vncKey(uint32_t keysym, bool down) {
  if (state != VncState::On) return;
  Event e = {4, (uint8_t)down, 0, 0, keysym};
  xQueueSend(events, &e, 0);
}
