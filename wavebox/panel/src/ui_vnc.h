// O navegador da wavebox (Chromium numa tela virtual, tools/wavebox/vnc) mostrado e tocado pelo painel, por VNC (vnc.h).
// O waveod liga e desliga o navegador por linhas na serial ("#vnc on|off|get"; a resposta é "!vnc|run=1|port=5900|ips=...").
#pragma once

// Desligado: ainda não dá para usar. true = volta o botão NAVEGADOR (VNC) na aba Rede (na box: WAVEOD_VNC=1 install-box.sh).
static constexpr bool VNC_ON = false;
#include <stdint.h>

void vncScreenCreate();
void vncScreenOpen();
void vncScreenShow(uint32_t nowMs);
void vncScreenLine(const char *line);   // a resposta do waveod, "!vnc|..."
void vncSend(const char *command);      // quem tem a serial: "on", "off", "get" (main.cpp; o simulador anota)
