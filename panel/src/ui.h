// A edição da cadeia da GP-150 em 480x320, com toque. Só LVGL: serve também ao simulador (sim/).
#pragma once
#include <stdint.h>

void uiCreate();
void uiCpu(unsigned percent); // o CPU de quem roda os efeitos, do mesmo jeito
void uiXruns(unsigned n);   // os cortes de áudio de quem roda os efeitos (waveod na box); sem isto, nada aparece
// searching: 0 = conectado, 1 = procurando, 2 = conectando
void uiShow(int link, uint32_t nowMs);
