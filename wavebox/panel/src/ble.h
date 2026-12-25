// Cliente BLE: procura a GP-150, conecta no canal do editor (af40) e reconecta sozinho.
#pragma once
#include <stdint.h>

enum class BleState { Searching, Connecting, Connected };

void bleBegin();
BleState bleState();
void bleRedial();           // derruba a conexão; ela é refeita sozinha
int bleSend(const uint8_t *packet, int len);      // 0 = não enviado
int bleReceive(uint8_t *packet, int max);         // 0 = nada
