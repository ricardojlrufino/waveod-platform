// Os efeitos VFX publicados no marketplace, como a vitrine os mostra. Sem rede: só os dados e a leitura da resposta.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

// Para que pedal o efeito tem versão: a GP-150 (gp150) e a wavebox (vfx-arm64, o que o waveod roda por conta própria).
enum : uint8_t { VFX_FOR_GP150 = 1, VFX_FOR_ARM64 = 2 };

struct VfxItem {
  char id[65], file[40];        // published/<id>/v<version>/<file>
  char file64[40];              // o mesmo, da versão para a wavebox
  uint8_t targets;              // VFX_FOR_*
  char cover[40];               // a imagem, na mesma pasta; "" = não tem
  uint32_t fxid;                // o número do efeito na pedaleira
  char name[40], author[40];
  char desc[900];
  float price;          // R$; 0 = grátis
  uint8_t menu;         // como em catalog.h
  uint8_t dsp, version;
};
static constexpr int VFX_MAX = 200;

const char *vfxSlot(int menu);

// Qual pedal está ligado: a wavebox (waveod-arm64) traz as versões vfx-arm64; qualquer outra, as da GP-150.
void vfxNative(bool on);
bool vfxNative();
bool vfxFits(const VfxItem &item);              // tem versão para o pedal ligado
const char *vfxFile(const VfxItem &item);       // o arquivo dessa versão          // o nome do tipo no site; nullptr = o site não tem esse tipo

// Uma página da resposta do Firestore: acrescenta os da GP-150 em items[n...]. Devolve o novo total, -1 = não é uma
// lista. token recebe o da página seguinte, vazio na última.
int vfxParse(const char *json, VfxItem *items, int n, char *token, int tokenMax);
void vfxText(char *to, size_t max, const char *from);      // só as letras que as fontes têm
std::string vfxField(const char *json, const char *name);

// O container para a GP-150 dentro de um arquivo .vfx: o tamanho, 0 = não há.
int vfxBox(const char *json, uint8_t *box, int max);
void vfxSort(VfxItem *items, int n);    // por nome
