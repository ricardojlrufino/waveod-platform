// A aba de log: o dmesg da box, mostrado no painel. A box manda as linhas pela serial como "!log <texto>" e
// termina com "!log end"; o painel pede com "#dmesg" (a box responde com as últimas linhas do kernel).
#pragma once
#include <stdint.h>

void logScreenCreate();
void logScreenOpen();
void logLine(const char *text);         // uma linha da box, sem o "!log "
void logSend(const char *command);      // quem tem a serial: "#dmesg" (main.cpp)
