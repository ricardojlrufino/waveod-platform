// A tela de ajustes da wavebox, pelo cabo: ganhos e volumes das interfaces de áudio, rede, disco e sobre.
// Fala com o waveod por linhas de texto na serial ("#cfg get", "#cfg set CHAVE VALOR", "#cfg save"; a resposta é
// uma linha "!cfg|chave=valor|..."): src/platform/linux/settings.c, na pasta de cima.
#pragma once
#include <stddef.h>
#include <stdint.h>

void settingsCreate();
void settingsOpen();
void settingsShow(uint32_t nowMs);
void settingsLine(const char *line);    // a resposta do waveod, "!cfg|..."
void settingsSend(const char *command); // quem tem a serial: "get", "set av 80", "save" (main.cpp; o simulador anota)
bool settingsBoxWifi(char *ssid, size_t size);   // a rede em que a box está, já com IP; false = nenhuma
void settingsRestartPanel();         // reinicia o ESP32 (main.cpp: ESP.restart(); o simulador anota)
