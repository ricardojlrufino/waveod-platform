// A vitrine dos efeitos VFX do marketplace e a escolha do Wi-Fi.
#pragma once

void shopCreate();
void shopOpen(int menu);        // já filtrada pelo tipo do bloco; -1 = todos
void shopWifi();                // a tela do Wi-Fi e da conta
void shopWifiBox();             // a mesma tela, mas a rede escolhida vai para a box (ela entra no Wi-Fi), não para o painel
void shopWifiLine(const char *line);   // a resposta da box, "!wifi|ok=1|..."
void wifiSend(const char *command);    // quem tem a serial: "join HEXSSID HEXSENHA" (main.cpp; o simulador anota)
void shopShow();                // a cada volta do programa
