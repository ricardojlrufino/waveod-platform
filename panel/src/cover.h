// As imagens dos pedais (WebP com fundo transparente), prontas para a tela.
#pragma once
#include <lvgl.h>

#include "vfx.h"

struct Cover {
  lv_image_dsc_t image;         // .data nullptr = não há
  void *pixels;
};
// lê a imagem guardada do efeito na altura pedida (a largura na proporção dela); solta a que estava em c
bool coverLoad(Cover *c, const VfxItem &item, int height);
void coverFree(Cover *c);
