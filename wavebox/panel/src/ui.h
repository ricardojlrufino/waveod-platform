// A edição da cadeia da GP-150 em 480x320, com toque. Só LVGL: serve também ao simulador (sim/).
#pragma once
#include <stdint.h>

void uiCreate();
void uiCpu(unsigned percent); // a barra DSP: o tempo do pior bloco de quem roda os efeitos, % do que ele dura
void uiSys(unsigned cpu, unsigned mem); // as barras CPU (todos os núcleos) e MEM (RAM) de quem roda os efeitos
void uiAudio(int connecting, int up);   // !audio: a placa está sendo conectada (AUDIO CONNECTING...) ou não está (PLACA AUSENTE)
void uiXruns(unsigned n);   // os cortes de áudio de quem roda os efeitos (waveod na box); sem isto, nada aparece
// searching: 0 = conectado, 1 = procurando, 2 = conectando
void uiShow(int link, uint32_t nowMs);
