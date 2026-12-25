#include "box.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_wifi.h>

#include "net.h"

// A rede que a box cria quando não há outra (web/wifi.py dela).
#ifndef BOX_AP_SSID
#define BOX_AP_SSID "GuitarFX"
#define BOX_AP_PASSWORD "12345678"
#endif
static constexpr int PORT = 8081;
static constexpr uint32_t POLL_MS = 1000, JOIN_MS = 12000;

struct Command { char path[16]; char body[400]; char key[10]; };    // key: o mais novo substitui o que espera

static SemaphoreHandle_t lock;
static BoxView view;                              // protegido por lock
static char modelPaths[BOX_FILES][64], irPaths[BOX_FILES][64];
static Command queue[8];
static int queued;
static volatile uint32_t revision;
static volatile bool wanted, running;
static constexpr int REPLY_MAX = 4096;
static char *reply;                               // a última linha "@..." da serial, sem o "@"; na PSRAM: a RAM interna está no limite
static SemaphoreHandle_t arrived;

static void publish(BoxLink link, const char *error = "") {
  xSemaphoreTake(lock, portMAX_DELAY);
  view.link = link;
  strlcpy(view.error, error, sizeof view.error);
  revision = revision + 1;
  xSemaphoreGive(lock);
}

// ---- Na tarefa da rede ------------------------------------------------------

static bool join(const char *ssid, const char *password) {
  if (!ssid[0] || !wanted) return false;
  WiFi.begin(ssid, password[0] ? password : nullptr);
  for (const uint32_t t0 = millis(); wanted && millis() - t0 < JOIN_MS; vTaskDelay(pdMS_TO_TICKS(100)))
    if (WiFi.status() == WL_CONNECTED) {
      xSemaphoreTake(lock, portMAX_DELAY);
      strlcpy(view.ssid, ssid, sizeof view.ssid);
      xSemaphoreGive(lock);
      return true;
    }
  WiFi.disconnect();
  return false;
}

static bool connect(bool apFirst) {             // apFirst: a box não estava na rede guardada
  char ssid[33] = "", password[65] = "";
  Preferences p;
  if (p.begin("wifi", true)) {                    // a mesma rede guardada pela tela do Wi-Fi
    p.getString("ssid", ssid, sizeof ssid);
    p.getString("password", password, sizeof password);
    p.end();
  }
  if (apFirst) return join(BOX_AP_SSID, BOX_AP_PASSWORD) || join(ssid, password);
  return join(ssid, password) || join(BOX_AP_SSID, BOX_AP_PASSWORD);
}

// Pergunta na rede quem é a box: ela responde "usbsr".
static bool find(IPAddress &box) {
  WiFiUDP udp;
  if (!udp.begin(PORT)) return false;
  bool found = false;
  for (int i = 0; i < 3 && !found && wanted; i++) {
    const IPAddress to[] = {WiFi.broadcastIP(), WiFi.gatewayIP()};     // no AP dela, ela é o gateway
    for (const IPAddress &ip : to) {
      udp.beginPacket(ip, PORT);
      udp.print("usbsr?");
      udp.endPacket();
    }
    for (const uint32_t t0 = millis(); !found && millis() - t0 < 700; vTaskDelay(pdMS_TO_TICKS(20))) {
      char answer[16] = "";
      if (udp.parsePacket() > 0 && udp.read(answer, sizeof answer - 1) > 0 && !strncmp(answer, "usbsr ", 6)) {
        box = udp.remoteIP();
        found = true;
      }
    }
  }
  udp.stop();
  return found;
}

static int indexOf(char (*paths)[64], int n, const char *path) {
  for (int i = 0; i < n; i++)
    if (!strcmp(paths[i], path)) return i;
  return -1;
}

static void files(JsonArrayConst from, char (*paths)[64], char (*names)[BOX_NAME], int &n) {
  n = 0;
  for (const char *path : from) {
    if (n == BOX_FILES || !path) break;
    strlcpy(paths[n], path, 64);
    const char *name = strrchr(path, '/');
    strlcpy(names[n], name ? name + 1 : path, BOX_NAME);
    if (char *dot = strrchr(names[n], '.')) *dot = 0;
    n++;
  }
}

// placa e canais (o modo vem de quem chama: "iface" é de view.io ou do preset)
static void readIo(JsonObjectConst o, BoxIo &io) {
  strlcpy(io.card, o["card"] | "GP150", sizeof io.card);
  io.in = o["in"] | 7;
  JsonArrayConst out = o["out"];
  io.out[0] = out[0] | 5;
  io.out[1] = out[1] | 6;
}

static bool parse(const String &body) {
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  JsonObjectConst s = doc["settings"], m = doc["meters"];
  if (s.isNull()) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  files(doc["models"], modelPaths, view.models, view.nmodels);
  files(doc["irs"], irPaths, view.irs, view.nirs);
  for (int c = 0; c < 2; c++) {
    JsonObjectConst a = s["amps"][c];
    BoxAmp &b = view.amp[c];
    b.model = c && !(s["dual"] | false) ? -1 : indexOf(modelPaths, view.nmodels, a["model"] | "");
    b.ir = indexOf(irPaths, view.nirs, a["ir"] | "");
    b.full = (a["slim"] | 1.0f) >= 0.5f;
    b.mute = a["amute"] | false;
    b.irbyp = a["irbyp"] | false;
    b.pan = a["pan"] | 0.0f;
    b.level = a["level"] | 0.0f;
  }
  view.gain = s["gain"] | 0.3f;
  JsonObjectConst defaults = doc["io_defaults"];
  JsonObjectConst io = doc["io"];
  readIo(io, view.io);
  view.io.iface = !strcmp(io["mode"] | "", "interface");
  readIo(defaults["sendreturn"], view.preset[0]);
  readIo(defaults["interface"], view.preset[1]);
  view.preset[0].iface = false;
  view.preset[1].iface = true;
  view.ncards = 0;
  for (const char *name : doc["cards"].as<JsonArrayConst>()) {
    if (view.ncards == BOX_FILES || !name) break;
    strlcpy(view.cards[view.ncards++], name, BOX_NAME);
  }
  view.active = !strcmp(doc["active"] | "", "active");
  view.playing = !m.isNull();
  view.cpu = m.isNull() ? 0 : (int)(100 * (m["avg_us"] | 0.0f) / (m["budget_us"] | 667.0f) + 0.5f);
  view.xruns = m["xruns"] | 0;
  view.uptime = doc["uptime"] | 0;
  view.link = BoxLink::On;
  revision = revision + 1;
  xSemaphoreGive(lock);
  return true;
}

static bool next(Command &c) {
  bool have = false;
  xSemaphoreTake(lock, portMAX_DELAY);
  if (queued) {
    c = queue[0];
    memmove(queue, queue + 1, --queued * sizeof *queue);
    have = true;
  }
  xSemaphoreGive(lock);
  return have;
}

// O código e o corpo de uma resposta, venha de onde vier.
static bool answered(int code, const String &body, bool command, const char *path) {
  const bool ok = code == 200 && parse(body);
  if (command && code != 200 && code > 0) {
    Serial.printf("Box: %s -> %d\n", path, code);
    publish(BoxLink::On, "A box recusou o comando");
  }
  return ok || code == 400;
}

// Pelo cabo: o pedido numa linha, a resposta noutra.
static bool exchangeSerial(uint32_t wait) {
  Command c;
  const bool have = next(c);
  xSemaphoreTake(arrived, 0);                     // uma resposta atrasada não vale para este pedido
  Serial.printf("\n@%s %s\n", have ? c.path : "/api/state", have ? c.body : "");
  if (xSemaphoreTake(arrived, pdMS_TO_TICKS(have ? 10000 : wait)) != pdTRUE) return false;
  const char *space = strchr(reply, ' ');
  if (!space) return false;
  if (!view.ssid[0]) strlcpy(view.ssid, "cabo USB", sizeof view.ssid);
  return answered(atoi(reply), String(space + 1), have, have ? c.path : "");
}

// Uma ida à box pelo Wi-Fi: o próximo comando da fila, ou o estado. false = ela não respondeu.
static bool exchange(const String &base) {
  Command c;
  const bool have = next(c);
  HTTPClient http;
  http.setConnectTimeout(2000);
  http.setTimeout(8000);                          // trocar de modelo reinicia o serviço
  if (!http.begin(base + (have ? c.path : "/api/state"))) return false;
  int code;
  if (have) {
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-GP", "1");
    code = http.POST((uint8_t *)c.body, strlen(c.body));
  } else {
    code = http.GET();
  }
  const bool ok = answered(code, code == 200 ? http.getString() : String(), have, have ? c.path : "");
  http.end();
  return ok;
}

static void waitNext() {
  for (uint32_t t0 = millis(); wanted && !queued && millis() - t0 < POLL_MS;) vTaskDelay(pdMS_TO_TICKS(20));
}

static void task(void *) {
  bool radio = false;
  publish(BoxLink::Search);
  for (bool other = false; wanted;) {
    view.ssid[0] = 0;
    if (exchangeSerial(1500)) {                   // o cabo primeiro: sem rádio
      for (int failed = 0; wanted && failed < 4;) {
        waitNext();
        failed = exchangeSerial(2000) ? 0 : failed + 1;
      }
      continue;
    }
    if (!wanted) break;
    if (!radio) {
      radio = true;
      WiFi.persistent(false);
      WiFi.mode(WIFI_STA);
      esp_wifi_start();
      WiFi.setSleep(true);                        // o rádio é dividido com o Bluetooth
    }
    publish(BoxLink::Wifi);
    if (!connect(other)) {
      if (wanted) publish(BoxLink::NoWifi, "Sem Wi-Fi: escolha a rede na tela do Wi-Fi");
      for (int i = 0; i < 50 && wanted; i++) vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    publish(BoxLink::Search);
    IPAddress ip;
    if (!find(ip)) {
      if (wanted) publish(BoxLink::Search, "A wavebox não respondeu nesta rede");
      WiFi.disconnect();
      other = !other;                             // na próxima, começa pela outra rede
      for (int i = 0; i < 20 && wanted; i++) vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    const String base = "http://" + ip.toString() + ":" + PORT;
    Serial.printf("Box: %s\n", base.c_str());
    for (int failed = 0; wanted && failed < 4 && WiFi.status() == WL_CONNECTED;) {
      failed = exchange(base) ? 0 : failed + 1;
      waitNext();
    }
    WiFi.disconnect();
  }
  if (radio) {
    WiFi.disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_wifi_stop();                              // como em net.cpp: WIFI_OFF trava com o BLE
  }
  running = false;
  vTaskDelete(nullptr);
}

// ---- Na tarefa da tela ------------------------------------------------------

void boxSerialLine(const char *line) {
  if (!arrived) return;
  strlcpy(reply, line + 1, REPLY_MAX);
  xSemaphoreGive(arrived);
}

void boxOpen() {
  if (!lock) lock = xSemaphoreCreateMutex();
  if (!reply) reply = (char *)ps_malloc(REPLY_MAX);
  if (!arrived && reply) arrived = xSemaphoreCreateBinary();
  if (netState() == NetState::Pictures) netCancel();
  wanted = true;
  if (running) return;                            // ainda fechando: a mesma tarefa continua
  running = true;
  queued = 0;
  view.link = BoxLink::Search;
  if (xTaskCreatePinnedToCore(task, "box", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
    running = false;
    publish(BoxLink::NoWifi, "Sem memória para o Wi-Fi");
  }
}

void boxClose() { wanted = false; }
uint32_t boxRevision() { return revision; }

void boxRead(BoxView *out) {
  if (!lock) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  *out = view;
  xSemaphoreGive(lock);
}

static void push(const char *path, const char *key, const char *body) {
  if (!lock) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  int at = 0;
  while (at < queued && strcmp(queue[at].key, key)) at++;
  if (at < (int)(sizeof queue / sizeof *queue)) {
    strlcpy(queue[at].path, path, sizeof queue[at].path);
    strlcpy(queue[at].key, key, sizeof queue[at].key);
    strlcpy(queue[at].body, body, sizeof queue[at].body);
    if (at == queued) queued++;
  }
  xSemaphoreGive(lock);
}

void boxSet(const char *key, int amp, float value) {
  char body[96], id[10];
  snprintf(id, sizeof id, "%s%d", key, amp);
  if (amp < 0) snprintf(body, sizeof body, "{\"key\":\"%s\",\"value\":%.2f}", key, value);
  else snprintf(body, sizeof body, "{\"key\":\"%s\",\"amp\":\"%c\",\"value\":%.2f}", key, 'a' + amp, value);
  if (!strcmp(key, "mute")) {
    view.mute = value != 0;
    revision = revision + 1;
  }
  push("/api/set", id, body);
}

void boxPower(bool on) { push("/api/power", "power", on ? "{\"on\":true}" : "{\"on\":false}"); }

void boxChain(const BoxAmp amp[2]) {
  JsonDocument doc;
  xSemaphoreTake(lock, portMAX_DELAY);
  doc["dual"] = amp[1].model >= 0;
  for (int c = 0; c < 2; c++) {
    JsonObject a = doc["amps"].add<JsonObject>();
    a["model"] = amp[c].model >= 0 ? modelPaths[amp[c].model] : "";
    a["ir"] = amp[c].ir >= 0 ? irPaths[amp[c].ir] : "";
    a["slim"] = amp[c].full ? 1 : 0;
  }
  xSemaphoreGive(lock);
  char body[sizeof Command::body];
  if (serializeJson(doc, body, sizeof body) < sizeof body - 1) push("/api/chain", "chain", body);
}

void boxIo(const BoxIo &io) {
  JsonDocument doc;
  doc["mode"] = io.iface ? "interface" : "sendreturn";
  doc["card"] = io.card;
  doc["in"] = io.in;
  JsonArray out = doc["out"].to<JsonArray>();
  out.add(io.out[0]);
  out.add(io.out[1]);
  char body[sizeof Command::body];
  if (serializeJson(doc, body, sizeof body) < sizeof body - 1) push("/api/io", "io", body);
}
