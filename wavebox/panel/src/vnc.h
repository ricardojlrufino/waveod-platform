// Um cliente VNC (RFB 3.8, sem senha, Raw e CopyRect em RGB565) para ver e tocar o navegador que a box mostra
// (tools/wavebox/vnc). Tudo roda numa tarefa própria; quem chama é a tarefa da tela.
#pragma once
#include <stdint.h>

enum class VncState { Off, Connecting, On, Failed };

void vncStart(const char *ips, uint16_t port);    // "10.0.0.5,192.168.1.9": tenta cada um; entra no Wi-Fi guardado se preciso
void vncStop();
VncState vncState();
const char *vncError();
const uint16_t *vncFrame(int *w, int *h);        // a tela da box em RGB565, na PSRAM; 0 até o servidor dizer o tamanho
uint32_t vncRevision();                          // muda quando chegam pixels

void vncPointer(int x, int y, int buttons);      // botões: 1 esquerdo, 2 meio, 4 direito, 8 roda para cima, 16 roda para baixo
void vncKey(uint32_t keysym, bool down);         // keysym do X11: o caractere, 0xff0d Enter, 0xff08 Backspace...
