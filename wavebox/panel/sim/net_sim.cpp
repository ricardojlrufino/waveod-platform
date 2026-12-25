// net.h sem rádio: duas redes ("Casa", senha "12345678", e "Aberta"), a vitrine lida do arquivo em $VFX_JSON, um celular
// que entra na conta em 1 s e o efeito baixado de $VFX_FILE.
#include "../src/net.h"
#include <fstream>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static VfxItem items[VFX_MAX];
static int count, left, nets;
static NetState state;
static uint32_t revision;
static const char *error = "", *saved = "";
static char when[12];
static bool good;
static int job, boxLen;         // job 1 = entrar, 2 = baixar, 3 = só testar a rede
static const char *account = "";
static uint8_t box[32000];
static const NetNetwork list[] = {{"Casa", false, -50}, {"Aberta", true, -70}, {"Vizinho com nome comprido 5G", false, -82}};
static int checked;
static bool cable, keepsOn;                                // "keep 1": como o painel do cabo, conectado depois de abrir a tela de efeitos ou de conectar
static void go(NetState s) { if (state == NetState::Idle) state = s, left = 100, error = "", revision++; }
void netBegin() {}
void netPoll() {
  if (state == NetState::Idle || --left) return;
  revision++;
  if (state == NetState::Scanning) nets = 3;
  else if (state == NetState::Joining && good) { saved = "Casa"; checked = 1;
    if (job == 3 && cable) keepsOn = true;
    if (job == 3 && keepsOn) { state = NetState::Idle; job = 0; return; }
    if (job == 3) { state = NetState::Online; left = 800; return; }
    printf("site: busca\n");                     // a partir daqui é o site: os ajustes não podem chegar aqui
    state = NetState::Loading; left = job == 1 ? 200 : 100;
    if (job) state = job == 1 ? NetState::Waiting : NetState::Downloading;
    return; }
  else if (state == NetState::Waiting) { state = NetState::Checking; left = 100; return; }
  else if (state == NetState::Checking) account = "Fulano de Tal";
  else if (state == NetState::Downloading) {
    std::ifstream f(getenv("VFX_FILE") ? getenv("VFX_FILE") : "");
    std::stringstream b;
    b << f.rdbuf();
    boxLen = vfxBox(b.str().c_str(), box, sizeof box);
    if (!boxLen) error = "O arquivo não está mais publicado";
  }
  else if (state == NetState::Online) ;
  else if (state == NetState::Joining) error = "Senha recusada", checked = *saved ? -1 : 0;
  else {
    std::ifstream f(getenv("VFX_JSON") ? getenv("VFX_JSON") : "");
    std::stringstream b;
    char token[400];
    b << f.rdbuf();
    const int n = vfxParse(b.str().c_str(), items, 0, token, sizeof token);
    if (n < 0) error = "Resposta inesperada do site";
    else count = n, vfxSort(items, n), strcpy(when, "15/12/2026");
  }
  state = NetState::Idle;
  job = 0;
}
NetState netState() { return state; }
uint32_t netRevision() { return revision; }
const char *netError() { return error; }
const char *netSaved() { return saved; }
static bool savedGood = true;
int netChecked() { return checked; }
void netSimSaved(bool right) { saved = "Casa", savedGood = right, checked = 0, revision++; }   // "saved 1|0": a senha guardada serve ou não
bool netKeeps();
bool netUp();
bool netLink(char *ssid, int *rssi, char *ip) {
  ssid[0] = ip[0] = 0;
  *rssi = 0;
  if (!netUp() && state != NetState::Loading && state != NetState::Pictures && state != NetState::Online) return false;      // o rádio só liga enquanto há o que buscar
  strcpy(ssid, saved), strcpy(ip, "192.168.1.77");
  *rssi = -61;
  return true;
}
void netSimKeep(bool on) { cable = on; }
void netHold() {
  if (cable && !keepsOn) printf("radio: ligado\n"), keepsOn = true, revision++;
}
bool netKeeps() { return keepsOn; }
bool netUp() { return keepsOn && *saved && checked >= 0 && state == NetState::Idle; }
void netScan() { go(NetState::Scanning); }
int netNetworks(const NetNetwork **l) { return *l = list, nets; }
void netJoin(const char *, const char *p, bool list) { good = !*p || !strcmp(p, "12345678"); job = list ? 0 : 3; go(NetState::Joining); }
void netTest() { good = savedGood; job = 3; go(NetState::Joining); }
void netLogin() { if (state == NetState::Idle) job = 1, good = true, go(NetState::Joining); }
void netCancel() {
  if (state == NetState::Online) state = NetState::Idle, job = 0, revision++;
  if (job == 1) state = NetState::Idle, job = 0, revision++; }
const char *netLoginUrl() { return "https://tonefx-marketplace.web.app/#/device-login?ip=192.168.100.123&k=AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8"; }
const char *netAccount() { return account; }
void netLogout() { account = ""; revision++; }
void netDownload(const VfxItem &) { if (state == NetState::Idle) job = 2, good = true, go(NetState::Joining); }
int netFile(const uint8_t **b) { const int n = state == NetState::Idle ? boxLen : 0; if (n) boxLen = 0, *b = box; return n; }
uint32_t netCovers() { return 0; }
int netCover(const VfxItem &e, uint8_t **file) {        // de $VFX_COVERS/<id>.webp
  std::ifstream f(std::string(getenv("VFX_COVERS") ? getenv("VFX_COVERS") : "") + "/" + e.id + ".webp", std::ios::binary);
  std::stringstream b;
  b << f.rdbuf();
  const std::string s = b.str();
  if (s.empty()) return 0;
  memcpy(*file = (uint8_t *)malloc(s.size()), s.data(), s.size());
  return s.size();
}
void netRefresh() { good = savedGood; go(NetState::Joining); }
int vfxList(const VfxItem **l) { return *l = items, count; }
const char *vfxWhen() { return when; }
