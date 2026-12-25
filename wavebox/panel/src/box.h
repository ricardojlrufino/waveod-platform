// A wavebox (usbsr, o NAM no USB Loop) vista daqui, pela interface web dela (porta 8081). Sem Arduino nesta face:
// serve também ao simulador. Tudo aqui se chama da tarefa da tela; a rede roda em tarefa própria.
#pragma once
#include <stdint.h>

static constexpr int BOX_FILES = 12, BOX_NAME = 24;

enum class BoxLink { Off, Wifi, Search, On, NoWifi };

struct BoxAmp {
  int model, ir;                         // índices em models/irs; ir -1 = sem IR; model -1 = sem amp (só o B)
  bool full, mute, irbyp;
  float pan, level;                      // -1..1 e dB
};

// Áudio USB: modo (Send/Return da GP-150 ou Interface, qualquer placa), placa ALSA e canais. Os canais são livres.
struct BoxIo {
  bool iface;                            // false = sendreturn, true = interface
  char card[BOX_NAME];
  int in, out[2];                        // canal de entrada; saídas L e R
};

struct BoxView {
  BoxLink link;
  bool active, playing, mute;            // serviço ligado; respondendo com áudio; mudo geral
  BoxAmp amp[2];
  float gain;
  int cpu, xruns, uptime;                // % do bloco, falhas, segundos
  int nmodels, nirs;
  char models[BOX_FILES][BOX_NAME], irs[BOX_FILES][BOX_NAME];
  BoxIo io;                              // o que a box está usando
  BoxIo preset[2];                       // sugestão de cada modo (sendreturn, interface), do servidor
  int ncards;
  char cards[BOX_FILES][BOX_NAME];       // placas ALSA da box
  char ssid[33], error[64];
};

// Pelo cabo (USB, a mesma serial do log) quando a box responde; senão pelo Wi-Fi. Um pedido é a linha
// "@/api/... {json}" e a resposta "@200 {json}"; o resto que passa na serial é ignorado dos dois lados.
void boxSerialLine(const char *line);    // o que chegou pela serial começando com "@"
void boxOpen();                          // procura a box
void boxClose();                         // desliga o rádio
uint32_t boxRevision();
void boxRead(BoxView *out);

void boxSet(const char *key, int amp, float value);     // "pan" "level" "amute" "irbyp" (amp 0/1), "gain" "mute" (amp -1)
void boxPower(bool on);
void boxChain(const BoxAmp amp[2]);                     // modelo, IR e lite/full: a box reinicia o áudio
void boxIo(const BoxIo &io);                            // modo, placa e canais USB: a box reinicia o áudio
