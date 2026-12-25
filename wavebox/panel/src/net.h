// O Wi-Fi, ligado só enquanto há o que buscar; a lista de efeitos VFX, guardada no aparelho; a conta do site.
// Tudo aqui se chama da tarefa da tela; a rede roda em tarefa própria.
#pragma once
#include <stdint.h>

#include "vfx.h"

enum class NetState { Idle, Scanning, Joining, Loading, Pictures, Waiting, Checking, Downloading,
                      Online };    // Online: o teste da rede (netJoin sem list, netTest), conectada por uns segundos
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
int netChecked();                       // a última conexão com a rede guardada: 1 = conectou, -1 = falhou, 0 = ainda não tentou
bool netLink(char *ssid, int *rssi, char *ip);   // o Wi-Fi do próprio painel agora (ssid 33, ip 16); false = desligado ou sem rede

void netHold();                         // abriram a tela de efeitos, ou conectaram pela do Wi-Fi: daqui em diante o painel do cabo fica na rede guardada, se houver uma
bool netKeeps();                        // já foi pedido (no do Bluetooth nunca é: o rádio só liga a cada busca)
bool netUp();                           // conectado agora (barato, para um ícone)

void netScan();
int netNetworks(const NetNetwork **list);
// Só a tela de efeitos fala com o site: list = busca também a vitrine. Sem ele a rede é testada e guardada, e mais nada.
void netJoin(const char *ssid, const char *password, bool list);   // guarda a rede se conectar
void netTest();                         // a rede guardada: conecta, sem falar com o site
void netRefresh();                      // com a rede guardada, busca a vitrine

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
