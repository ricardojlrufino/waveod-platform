#include "net.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <mbedtls/base64.h>
#include <mbedtls/gcm.h>
#include <mbedtls/platform.h>
#include <string>

#include "roots.h"

// A leitura da coleção "effects" é pública (firestore.rules do fx-studio): nem chave nem conta.
static const char *URL =
    "https://firestore.googleapis.com/v1/projects/tonefx-marketplace/databases/(default)/documents/effects"
    "?prettyPrint=false&pageSize=10&mask.fieldPaths=name&mask.fieldPaths=slot&mask.fieldPaths=author&mask.fieldPaths=price"
    "&mask.fieldPaths=dsp&mask.fieldPaths=target&mask.fieldPaths=targets&mask.fieldPaths=version&mask.fieldPaths=files.vfx&mask.fieldPaths=files.cover&mask.fieldPaths=ports&mask.fieldPaths=fxid&mask.fieldPaths=description";
static const char *CACHE = "/vfx.bin";
static constexpr uint32_t MAGIC = 0x34584656;   // muda junto com VfxItem
static constexpr uint32_t JOIN_MS = 15000;

// A página de entrada do site (fx-studio: cloud/DeviceLogin.tsx) e os serviços do Firebase que ela usa. A chave é a pública
// do site, a mesma do vfx-sdk: quem autoriza são as regras, pela conta.
#ifndef SITE
#define SITE "https://tonefx-marketplace.web.app"
#endif
static const char *API_KEY = "AIzaSyAEEsAi3PvrRhMwhXBlhtB845_dA-RLVJs";
static const char *BUCKET = "tonefx-marketplace.firebasestorage.app";
static constexpr uint32_t LOGIN_MS = 5 * 60000;
static constexpr int COVER_MAX = 100 * 1024, TOKEN_MAX = 2048, FILE_MAX = 32000, JSON_MAX = 512 * 1024;

struct CacheHead {
  uint32_t magic, size, count;
  char when[12];
};

static VfxItem *items, *incoming, *view;       // view: só os que têm versão para o pedal ligado (vfxList)
static int count, incomingCount;
static char when[12], incomingWhen[12];
static NetNetwork networks[NETWORKS_MAX], found[NETWORKS_MAX];
static int networkCount, foundCount;
static char savedSsid[33], ssid[33], password[65];
static char error[80], taskError[80];
static NetState state = NetState::Idle;
static volatile NetState taskState;
static volatile bool finished, cancelled, listReady;   // listReady: a lista nova pode ir para a tela
static volatile uint32_t covers;
static bool typed;                              // a senha veio da tela, não da guardada: tem de ser provada
static bool joined, gotList, gotLogin, lostLogin;
// O rádio começa desligado. Pelo cabo não há Bluetooth dividindo o rádio: ele fica ligado depois de abrir a tela de efeitos ou de conectar.
static volatile bool hold;                      // netHold()
static volatile bool radio;                     // ligado
static constexpr uint32_t KEEP_MS = 30000;      // sem conexão, tenta de novo a cada tanto
static volatile bool keeping;                   // a tarefa keep() está mexendo no rádio
enum Job { SCAN, JOIN, LIST, LOGIN, DOWNLOAD };
static constexpr uint32_t ONLINE_MS = 4000;     // o teste da rede fica conectado este tempo, para a tela mostrar
static Job job;
static uint8_t loginKey[32];
static char loginUrl[160];
static char *token, *newToken;                  // o acesso guardado (PSRAM); o que o celular mandou
static char account[64], newAccount[64];
static std::string idToken;                     // de uma hora; só na tarefa da rede
static uint32_t idTokenAt;
static VfxItem wanted;
static uint8_t *box;
static int boxLen;
static uint32_t revision;
static int checked;                             // netChecked()

// ---- Na tarefa da rede ------------------------------------------------------

static void fail(const char *text) { strlcpy(taskError, text, sizeof taskError); }

static void doScan() {
  const int n = WiFi.scanNetworks();
  foundCount = 0;
  for (int i = 0; i < n && foundCount < NETWORKS_MAX; i++) {    // vêm da mais forte para a mais fraca
    const String name = WiFi.SSID(i);
    bool known = !name.length();
    for (int k = 0; k < foundCount; k++) known |= name == found[k].ssid;
    if (known) continue;
    NetNetwork &w = found[foundCount++];
    strlcpy(w.ssid, name.c_str(), sizeof w.ssid);
    w.open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    w.rssi = WiFi.RSSI(i);
  }
  WiFi.scanDelete();
  if (n < 0) fail("Não consegui procurar as redes");
}

static void radioOn() {
  radio = true;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  esp_wifi_start();                             // da segunda vez em diante está só parado
  WiFi.setSleep(true);                          // o rádio é dividido com o Bluetooth: sem isto o ESP32 aborta
}

// Pede a conexão com a rede guardada e não espera por ela.
static void beginSaved() {
  char s[33] = "", w[65] = "";
  Preferences p;
  if (p.begin("wifi", true)) {
    p.getString("ssid", s, sizeof s);
    p.getString("password", w, sizeof w);
    p.end();
  }
  if (s[0]) WiFi.begin(s, w[0] ? w : nullptr);
  memset(w, 0, sizeof w);
}

static void radioOff() {
  WiFi.disconnect();
  vTaskDelay(pdMS_TO_TICKS(100));
  esp_wifi_stop();                              // desmontar tudo (WIFI_OFF) trava por segundos com o BLE
  radio = false;
}

static void keep(void *) {
  radioOn();
  WiFi.setAutoReconnect(true);
  beginSaved();
  keeping = false;
  vTaskDelete(nullptr);
}

static bool doJoin() {
  static volatile uint8_t reason;
  reason = 0;
  const auto id = WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) { reason = info.wifi_sta_disconnected.reason; },
                               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  if (hold) {
    if (WiFi.status() == WL_CONNECTED && !strcmp(ssid, savedSsid) && !typed && WiFi.SSID() == ssid) {      // já está nela
      WiFi.removeEvent(id);
      return true;
    }
    // Também no meio de uma tentativa com a guardada: senão a conexão dela passaria pela da rede nova.
    WiFi.disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
    reason = 0;
  }
  WiFi.begin(ssid, password[0] ? password : nullptr);
  const uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < JOIN_MS) vTaskDelay(pdMS_TO_TICKS(100));
  WiFi.removeEvent(id);
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.printf("Wi-Fi: falhou, motivo %d\n", reason);
  fail(reason == WIFI_REASON_NO_AP_FOUND ? "Rede não encontrada"
       : reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || reason == WIFI_REASON_HANDSHAKE_TIMEOUT
           ? "Senha recusada" : "Não consegui conectar ao Wi-Fi");
  return false;
}

static void dateOf(const String &header) {      // "Tue, 15 Dec 2026 20:11:02 GMT"
  static const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char m[4] = "";
  int d = 0, y = 0;
  incomingWhen[0] = 0;
  if (sscanf(header.c_str(), "%*[^,], %d %3s %d", &d, m, &y) != 3) return;
  const char *at = strstr(months, m);
  if (at) snprintf(incomingWhen, sizeof incomingWhen, "%02d/%02d/%04d", d % 100, (int)(at - months) / 3 + 1, y % 10000);
}

static void doLoad() {
  char token[400] = "";
  int n = 0;
  WiFiClientSecure client;
  client.setCACert(GOOGLE_ROOTS);
  HTTPClient http;
  http.setReuse(true);
  http.setTimeout(10000);
  const char *headers[] = {"Date"};
  do {
    String url = URL;
    if (token[0]) {
      url += "&pageToken=";
      for (const char *p = token; *p; p++) {
        char hex[4];
        if (isalnum((unsigned char)*p) || strchr("-_.~", *p)) url += *p;
        else snprintf(hex, sizeof hex, "%%%02X", (unsigned char)*p), url += hex;
      }
    }
    if (!http.begin(client, url)) return fail("Endereço inválido");
    http.collectHeaders(headers, 1);
    const int code = http.GET();
    if (code != 200) {
      Serial.printf("Vitrine: HTTP %d\n", code);
      http.end();
      return fail(code < 0 ? "O site não respondeu" : "O site recusou a consulta");
    }
    dateOf(http.header("Date"));
    const String body = http.getString();
    http.end();
    n = vfxParse(body.c_str(), incoming, n, token, sizeof token);
    Serial.printf("Vitrine: %d bytes, %d efeitos; interna %u, minima %u\n", body.length(), n, ESP.getFreeHeap(), ESP.getMinFreeHeap());
    if (n < 0) return fail("Resposta inesperada do site");
  } while (token[0] && n < VFX_MAX);
  vfxSort(incoming, n);
  incomingCount = n;
  gotList = true;

  File f = LittleFS.open(CACHE, "w");
  if (!f) return;
  CacheHead h = {MAGIC, sizeof(VfxItem), (uint32_t)n, ""};
  strlcpy(h.when, incomingWhen, sizeof h.when);
  f.write((uint8_t *)&h, sizeof h);
  f.write((uint8_t *)incoming, n * sizeof(VfxItem));
  f.close();
}

// ---- A conta ----------------------------------------------------------------

static int unbase64(const char *from, uint8_t *to, size_t max) {        // o alfabeto dos endereços, sem "="
  std::string s(from);
  for (char &c : s) c = c == '-' ? '+' : c == '_' ? '/' : c;
  s.append((4 - s.size() % 4) % 4, '=');
  size_t n = 0;
  return mbedtls_base64_decode(to, max, &n, (const uint8_t *)s.data(), s.size()) ? 0 : n;
}

// "<iv 12><cifrado><selo 16>", com AES-256-GCM: só quem leu o código da tela faz um que abra.
static bool openSealed(const char *text) {
  uint8_t *raw = (uint8_t *)ps_malloc(2 * TOKEN_MAX), *plain = (uint8_t *)ps_calloc(1, 2 * TOKEN_MAX);
  bool good = false;
  const int n = raw && plain ? unbase64(text, raw, 2 * TOKEN_MAX) : 0;
  if (n > 28) {
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    good = !mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, loginKey, 256) &&
           !mbedtls_gcm_auth_decrypt(&gcm, n - 28, raw, 12, nullptr, 0, raw + n - 16, 16, raw + 12, plain);
    mbedtls_gcm_free(&gcm);
  }
  if (good) {                                   // "<token>\n<nome>"
    char *name = strchr((char *)plain, '\n');
    good = name && name - (char *)plain < TOKEN_MAX && name > (char *)plain;
    if (good) {
      *name = 0;
      strlcpy(newToken, (char *)plain, TOKEN_MAX);
      vfxText(newAccount, sizeof newAccount, name + 1);
    }
  }
  if (plain) memset(plain, 0, 2 * TOKEN_MAX);
  free(raw);
  free(plain);
  return good;
}

static void doWait() {                          // um pedido só interessa: GET /?d=<cifrado>
  char key[48];
  size_t n = 0;
  esp_fill_random(loginKey, sizeof loginKey);   // o rádio está ligado: é aleatório de verdade
  mbedtls_base64_encode((uint8_t *)key, sizeof key, &n, loginKey, sizeof loginKey);
  key[43] = 0;                                  // sem o "="
  for (char *p = key; *p; p++) *p = *p == '+' ? '-' : *p == '/' ? '_' : *p;
  snprintf(loginUrl, sizeof loginUrl, "%s/#/device-login?ip=%s&k=%s", SITE, WiFi.localIP().toString().c_str(), key);
  WiFiServer server(80);
  server.begin();
  taskState = NetState::Waiting;
  const uint32_t t0 = millis();
  while (!gotLogin && !cancelled) {
    if (millis() - t0 > LOGIN_MS) { fail("O código venceu: tente de novo"); break; }
    if (WiFi.status() != WL_CONNECTED) { fail("O Wi-Fi caiu: tente de novo"); break; }
    WiFiClient c = server.available();
    if (!c) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    std::string head;
    for (const uint32_t t = millis(); c.connected() && millis() - t < 1500 && head.size() < 8192 && head.find("\r\n\r\n") == head.npos && !cancelled;) {
      if (c.available()) head += (char)c.read();
      else vTaskDelay(1);
    }
    if (head.empty()) { c.stop(); continue; }   // o navegador abre conexões à toa
    const size_t end = head.find(' ', 4);
    const bool ours = !head.compare(0, 8, "GET /?d=") && end != head.npos;
    if (ours) gotLogin = openSealed(head.substr(8, end - 8).c_str());
    c.printf("HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n"
             "<!doctype html><meta name=viewport content='width=device-width'><title>waveOD</title>"
             "<body style='background:#0a0a09;color:#edebe6;font:20px sans-serif;text-align:center;padding:20vh 24px'>%s"
             "<script>history.replaceState(0,'','/')</script>",
             ours ? "200 OK" : "404 Not Found",
             gotLogin ? "<h1>Pronto</h1>Volte para a tela do controlador." : "<h1>Código vencido</h1>Leia de novo o código que está na tela do controlador.");
    c.flush();
    vTaskDelay(pdMS_TO_TICKS(300));
    c.stop();
  }
  server.end();
  memset(loginKey, 0, sizeof loginKey);
}

// O acesso guardado vale até a pessoa sair dele no site; com ele se pede o de uma hora, que abre os arquivos.
static bool doSignIn(const char *refresh) {
  if (!idToken.empty() && millis() - idTokenAt < 50 * 60000) return true;
  WiFiClientSecure client;
  client.setCACert(GOOGLE_ROOTS);
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, String("https://securetoken.googleapis.com/v1/token?key=") + API_KEY)) return fail("Endereço inválido"), false;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  const int code = http.POST(String("grant_type=refresh_token&refresh_token=") + refresh);
  const String body = http.getString();
  http.end();
  if (code != 200) {
    Serial.printf("Conta: HTTP %d\n", code);
    lostLogin = code == 400 || code == 401 || code == 403;
    return fail(code < 0 ? "O site não respondeu" : lostLogin ? "O acesso venceu: entre de novo" : "O site recusou o acesso"), false;
  }
  idToken = vfxField(body.c_str(), "id_token");
  idTokenAt = millis();
  if (idToken.empty()) return fail("Resposta inesperada do site"), false;
  return true;
}

static String fileUrl(const VfxItem &e, const char *file) {     // "" = nome estranho
  String url = String("https://firebasestorage.googleapis.com/v0/b/") + BUCKET + "/o/published%2F" + e.id + "%2Fv" + e.version + "%2F" + file + "?alt=media";
  for (const char *p = url.c_str(); *p; p++)
    if (!isalnum((unsigned char)*p) && !strchr("-_.~:/?=%", *p)) return "";
  return url;
}

static void doDownload() {
  const String url = fileUrl(wanted, vfxFile(wanted));
  if (!url.length()) return fail("Endereço inválido");
  WiFiClientSecure client;
  client.setCACert(GOOGLE_ROOTS);
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, url)) return fail("Endereço inválido");
  http.addHeader("Authorization", (String("Firebase ") + idToken.c_str()).c_str());
  const int code = http.GET();
  Serial.printf("Efeito: HTTP %d, %d bytes\n", code, http.getSize());
  if (code == 200 && http.getSize() <= JSON_MAX) {
    const String body = http.getString();
    boxLen = vfxBox(body.c_str(), box, FILE_MAX);
    if (!boxLen) fail(vfxNative() ? "O arquivo não tem a versão para este equipamento" : "O arquivo não tem a versão da GP-150");
  } else if (code == 401) {
    idToken.clear();
    fail("O site recusou o acesso: tente de novo");
  } else if (code == 403) {
    fail(wanted.price > 0 ? "Efeito pago: compre no site com esta conta" : "Sua conta precisa ter créditos no site");
  } else {
    fail(code < 0 ? "O site não respondeu" : code == 404 ? "O arquivo não está mais publicado" : "Não consegui baixar o efeito");
  }
  http.end();
}

// ---- As imagens, guardadas uma vez por versão ---------------------------------

static void coverPath(char *to, size_t n, const VfxItem &e) {
  uint32_t h = 2166136261u;
  for (const char *part : {e.id, e.cover})
    for (const char *p = part; ; p++) {
      h = (h ^ (uint8_t)*p) * 16777619u;
      if (!*p) break;
    }
  snprintf(to, n, "/pic/%08x%02x", (unsigned)(h ^ e.version), e.version);
}

static void doPictures(const VfxItem *list, int n) {
  char path[32];
  LittleFS.mkdir("/pic");
  std::string kept;
  for (int i = 0; i < n; i++) coverPath(path, sizeof path, list[i]), kept += path, kept += ' ';
  std::string old;                              // as que saíram do site
  File dir = LittleFS.open("/pic");
  for (File f = dir.openNextFile(); f; f = dir.openNextFile())
    if (kept.find(std::string("/pic/") + f.name()) == kept.npos) old += f.name(), old += '\n';
  dir.close();
  for (size_t at = 0, end; (end = old.find('\n', at)) != old.npos; at = end + 1) LittleFS.remove(("/pic/" + old.substr(at, end - at)).c_str());

  WiFiClientSecure client;
  client.setCACert(GOOGLE_ROOTS);
  HTTPClient http;
  http.setReuse(true);
  http.setTimeout(8000);
  uint8_t *buf = (uint8_t *)ps_malloc(COVER_MAX);
  for (int i = 0, bad = 0; buf && i < n && bad < 3 && !cancelled; i++) {
    const VfxItem &e = list[i];
    coverPath(path, sizeof path, e);
    if (!e.cover[0] || LittleFS.exists(path)) continue;
    const String url = fileUrl(e, e.cover);
    if (!url.length() || !http.begin(client, url)) continue;
    const int code = http.GET(), size = http.getSize();
    int got = 0;
    if (code == 200 && size > 0 && size <= COVER_MAX && LittleFS.totalBytes() - LittleFS.usedBytes() > (size_t)size + 32768) {
      got = http.getStream().readBytes(buf, size);
      if (got == size) {
        File f = LittleFS.open(path, "w");
        const bool whole = f && (int)f.write(buf, size) == size;
        if (f) f.close();
        if (whole) covers = covers + 1;
        else LittleFS.remove(path);
      }
    }
    if (code != 200 || got != size) bad++;
    http.end();
  }
  free(buf);
  Serial.printf("Imagens: %u novas; interna %u, minima %u; guardado %u de %u\n", (unsigned)covers, ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
}

static void task(void *) {
  while (keeping) vTaskDelay(pdMS_TO_TICKS(20));
  if (hold && job == SCAN && WiFi.status() != WL_CONNECTED) WiFi.disconnect();    // procurar falha no meio de uma tentativa
  radioOn();
  if (job == SCAN) {
    doScan();
  } else if (doJoin()) {
    joined = true;
    if (job == JOIN) netHold();                 // quem toca em conectar espera continuar conectado
    if (job == JOIN && !hold) {
      taskState = NetState::Online;
      for (const uint32_t t0 = millis(); !cancelled && millis() - t0 < ONLINE_MS;) vTaskDelay(pdMS_TO_TICKS(100));
    } else if (job == LIST) {
      taskState = NetState::Loading;
      doLoad();
      if (gotList) {
        const VfxItem *list = incoming;         // passa a ser a da tela, que só a lê
        const int n = incomingCount;
        listReady = true;
        while (listReady) vTaskDelay(1);
        taskState = NetState::Pictures;
        doPictures(list, n);
      }
    } else if (job == LOGIN) {
      doWait();
      if (gotLogin) {
        taskState = NetState::Checking;
        idToken.clear();
        gotLogin = doSignIn(newToken);
        lostLogin = false;
      }
    } else {
      taskState = NetState::Checking;
      if (doSignIn(token)) {
        taskState = NetState::Downloading;
        doDownload();
      }
    }
  }
  if (hold) {
    if (job != SCAN && !joined) WiFi.disconnect(), vTaskDelay(pdMS_TO_TICKS(100));
    if (WiFi.status() != WL_CONNECTED && (job == SCAN || !joined)) beginSaved();   // de volta à guardada
    finished = true;
    vTaskDelete(nullptr);
    return;
  }
  radioOff();
  finished = true;
  vTaskDelete(nullptr);
}

static void start(Job j) {
  if (state != NetState::Idle) return;
  job = j;
  joined = gotList = gotLogin = lostLogin = finished = cancelled = listReady = false;
  boxLen = 0;
  taskError[0] = error[0] = 0;
  Serial.printf("Rede: %s\n", j == SCAN ? "procurar redes" : j == JOIN ? "testar a rede" : j == LIST ? "lista" : j == LOGIN ? "entrar" : "baixar");
  state = taskState = j == SCAN ? NetState::Scanning : NetState::Joining;
  revision++;
  if (xTaskCreatePinnedToCore(task, "rede", 12288, nullptr, 1, nullptr, 0) != pdPASS) {
    strlcpy(error, "Sem memória para o Wi-Fi", sizeof error);
    state = NetState::Idle;
  }
}

// ---- Na tarefa da tela ------------------------------------------------------

void netBegin() {
  // O TLS pede uns 50 KB: na memória interna, com os dois rádios ligados, falta para conferir o certificado, e ele
  // é recusado como se fosse falso. Os buffers grandes vão para a PSRAM; as contas não: com elas lá, o site recusa.
  mbedtls_platform_set_calloc_free([](size_t n, size_t size) {
    return heap_caps_calloc(n, size, n * size >= 4096 ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }, heap_caps_free);
  items = (VfxItem *)ps_calloc(VFX_MAX, sizeof(VfxItem));
  incoming = (VfxItem *)ps_calloc(VFX_MAX, sizeof(VfxItem));
  view = (VfxItem *)ps_calloc(VFX_MAX, sizeof(VfxItem));
  box = (uint8_t *)ps_malloc(FILE_MAX);
  token = (char *)ps_calloc(1, TOKEN_MAX);
  newToken = (char *)ps_calloc(1, TOKEN_MAX);
  Preferences p;
  if (p.begin("conta", true)) {
    if (p.getString("token", token, TOKEN_MAX)) p.getString("nome", account, sizeof account);
    p.end();
  }
  if (p.begin("wifi", true)) {
    p.getString("ssid", savedSsid, sizeof savedSsid);
    p.end();
  }
  if (!LittleFS.begin(true, "/littlefs", 5, "spiffs")) return;
  File f = LittleFS.open(CACHE, "r");
  CacheHead h;
  if (!f || f.read((uint8_t *)&h, sizeof h) != sizeof h || h.magic != MAGIC || h.size != sizeof(VfxItem) || h.count > VFX_MAX) return;
  if (f.read((uint8_t *)items, h.count * h.size) != h.count * h.size) return;
  count = h.count;
  h.when[sizeof h.when - 1] = 0;
  strlcpy(when, h.when, sizeof when);
}

static void keepPoll() {
  static uint32_t at;
  static bool was, tried;
  const bool up = netUp();
  if (up != was) {
    was = up;
    revision++;
    Serial.printf("Wi-Fi: %s %s, %d dBm; interna livre %u, minima %u, maior bloco %u\n", up ? "ligado" : "caiu", WiFi.localIP().toString().c_str(),
                  up ? WiFi.RSSI() : 0, ESP.getFreeHeap(), ESP.getMinFreeHeap(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  }
  if (up || keeping || !savedSsid[0] || (tried && millis() - at < KEEP_MS)) return;
  tried = true;
  at = millis();
  keeping = true;
  if (xTaskCreatePinnedToCore(keep, "wifi", 4096, nullptr, 1, nullptr, 0) != pdPASS) keeping = false;
}

void netPoll() {
  if (state == NetState::Idle) {
    if (hold) keepPoll();
    return;
  }
  if (listReady) {                              // a tarefa espera por isto
    VfxItem *old = items;
    items = incoming;
    incoming = old;
    count = incomingCount;
    strlcpy(when, incomingWhen, sizeof when);
    listReady = false;
    revision++;
  }
  if (state != taskState) state = taskState, revision++;
  if (!finished) return;
  finished = false;
  if (job == SCAN) {
    memcpy(networks, found, sizeof networks);
    networkCount = foundCount;
  }
  if (joined) {
    Preferences p;
    if (p.begin("wifi", false)) {
      p.putString("ssid", ssid);
      p.putString("password", password);
      p.end();
    }
    strlcpy(savedSsid, ssid, sizeof savedSsid);
  }
  if (job != SCAN && !strcmp(ssid, savedSsid)) checked = joined ? 1 : -1;
  memset(password, 0, sizeof password);
  if (gotLogin) {
    strlcpy(token, newToken, TOKEN_MAX);
    strlcpy(account, newAccount[0] ? newAccount : "conta do site", sizeof account);
    Preferences p;
    if (p.begin("conta", false)) {
      p.putString("token", token);
      p.putString("nome", account);
      p.end();
    }
  }
  memset(newToken, 0, TOKEN_MAX);
  if (lostLogin) netLogout();
  strlcpy(error, taskError, sizeof error);
  state = NetState::Idle;
  revision++;
}

NetState netState() { return state; }
uint32_t netRevision() { return revision; }
const char *netError() { return error; }
const char *netSaved() { return savedSsid; }
int netChecked() { return checked; }
void netHold() {
#ifdef PEDAL_UART
  hold = true;
#endif
}
bool netKeeps() { return hold; }
bool netUp() { return radio && !keeping && WiFi.status() == WL_CONNECTED; }
void netScan() { start(SCAN); }
int netNetworks(const NetNetwork **list) { return *list = networks, networkCount; }

void netJoin(const char *s, const char *p, bool list) {
  if (state != NetState::Idle) return;
  strlcpy(ssid, s, sizeof ssid);
  strlcpy(password, p, sizeof password);
  typed = true;
  start(list ? LIST : JOIN);
}

static void startSaved(Job j) {
  if (state != NetState::Idle || !savedSsid[0]) return;
  Preferences p;
  if (!p.begin("wifi", true)) return;
  p.getString("password", password, sizeof password);
  p.end();
  strlcpy(ssid, savedSsid, sizeof ssid);
  typed = false;
  start(j);
}

bool netLink(char *ssidOut, int *rssi, char *ip) {
  ssidOut[0] = ip[0] = 0;
  *rssi = 0;
  if (state != NetState::Idle && state != NetState::Waiting && state != NetState::Loading && state != NetState::Pictures &&
      state != NetState::Checking && state != NetState::Downloading && state != NetState::Online)
    return false;                               // procurando ou entrando: o rádio está sendo mexido
  if (keeping || WiFi.status() != WL_CONNECTED) return false;
  strlcpy(ssidOut, WiFi.SSID().c_str(), 33);
  *rssi = WiFi.RSSI();
  strlcpy(ip, WiFi.localIP().toString().c_str(), 16);
  return true;
}

void netRefresh() { startSaved(LIST); }
void netTest() { startSaved(JOIN); }

void netLogin() { startSaved(LOGIN); }
void netCancel() { cancelled = true; }
const char *netLoginUrl() { return loginUrl; }
const char *netAccount() { return account; }

void netLogout() {
  Preferences p;
  if (p.begin("conta", false)) {
    p.clear();
    p.end();
  }
  memset(token, 0, TOKEN_MAX);
  account[0] = 0;
  idTokenAt = millis() - 60 * 60000;            // o de uma hora também não serve mais
  revision++;
}

void netDownload(const VfxItem &item) {
  if (state != NetState::Idle || !token[0]) return;
  wanted = item;
  startSaved(DOWNLOAD);
}

int netFile(const uint8_t **out) {
  if (state != NetState::Idle || !boxLen) return 0;
  const int n = boxLen;
  boxLen = 0;
  *out = box;
  return n;
}

uint32_t netCovers() { return covers; }

int netCover(const VfxItem &item, uint8_t **file) {
  char path[32];
  coverPath(path, sizeof path, item);
  if (!item.cover[0] || !LittleFS.exists(path)) return 0;
  File f = LittleFS.open(path, "r");
  const int n = f ? f.size() : 0;
  if (n <= 0 || n > COVER_MAX || !(*file = (uint8_t *)ps_malloc(n))) return 0;
  if ((int)f.read(*file, n) == n) return n;
  free(*file);
  return 0;
}

int vfxList(const VfxItem **list) {
  static uint32_t fromRevision = ~0u;           // para que pedal e de qual lista a vista foi feita
  static int shown;
  static bool fromNative;
  if (!items || !view) return *list = items, 0;
  if (fromRevision != revision || fromNative != vfxNative()) {
    fromRevision = revision, fromNative = vfxNative(), shown = 0;
    for (int i = 0; i < count; i++)
      if (vfxFits(items[i])) view[shown++] = items[i];
  }
  *list = view;
  return shown;
}
const char *vfxWhen() { return when; }
