// O Wi-Fi, ligado só enquanto há o que buscar; a lista de efeitos VFX, guardada no aparelho; a conta do site.
// Tudo aqui se chama da tarefa da tela; a rede roda em tarefa própria.
#pragma once
#include <stdint.h>

#include "vfx.h"

enum class NetState { Idle, Scanning, Joining, Loading, Pictures, Waiting, Checking, Downloading };
struct NetNetwork {
  char ssid[33];
  bool open;
  int8_t rssi;
};
static constexpr int NETWORKS_MAX = 20;

void netBegin();
void netPoll();                         // entrega o que a tarefa da rede terminou
NetState netState();
uint32_t netRevision();                 // muda quando algo abaixo muda
const char *netError();                 // "" = deu certo
const char *netSaved();                 // a rede guardada, "" = nenhuma
bool netLink(char *ssid, int *rssi, char *ip);   // o Wi-Fi do próprio painel agora (ssid 33, ip 16); false = desligado ou sem rede

void netScan();
int netNetworks(const NetNetwork **list);
void netJoin(const char *ssid, const char *password);   // guarda a rede se conectar, e busca a vitrine
void netRefresh();                      // com a rede guardada

// A conta: o celular abre netLoginUrl() (num código QR), entra no site e o site manda o acesso para cá, cifrado com uma
// chave que só está no código. Serve para baixar os efeitos.
void netLogin();                        // com a rede guardada; Waiting = netLoginUrl() pronto
void netCancel();                       // desiste de esperar o celular, ou do resto das imagens
const char *netLoginUrl();
const char *netAccount();               // "" = ninguém entrou
void netLogout();

void netDownload(const VfxItem &item);
int netFile(const uint8_t **box);       // o efeito que chegou, uma vez só; vale até o próximo netDownload. 0 = nenhum

int netCover(const VfxItem &item, uint8_t **file);      // a imagem guardada, para dar free(); 0 = não há
uint32_t netCovers();                   // muda quando chegam imagens

int vfxList(const VfxItem **items);
const char *vfxWhen();                  // o dia da última busca, "" = nunca
