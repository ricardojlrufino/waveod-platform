// O navegador da box por VNC só existe no firmware (ESP32, Wi-Fi): no simulador as chamadas não fazem nada.
#include "../src/ui_vnc.h"

void vncScreenCreate() {}
void vncScreenOpen() {}
void vncScreenShow(uint32_t) {}
void vncScreenLine(const char *) {}
void vncSend(const char *) {}
