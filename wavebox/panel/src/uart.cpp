// O mesmo de ble.h pelo cabo USB, até o waveod rodando na wavebox (env:cabo). Os pacotes do canal do editor vão em
// quadros COBS entre zeros (cobs.h); o texto entre eles são os comandos de teste e as respostas "@" da box.
#ifdef PEDAL_UART
#include <Arduino.h>

#include "../../../src/platform/linux/cobs.h"
#include "ble.h"

// TEXT: the box sends the kernel log in one burst ("!log", up to 80 lines of ~200 bytes): it must fit
static constexpr int PACKET_MAX = LINK_PACKET, QUEUE = 40, TEXT = 20480;

static uint8_t packets[QUEUE][PACKET_MAX], lengths[QUEUE];
static int first, count;
static uint8_t frame[LINK_FRAME];
static int got;
static bool inFrame, up;
static char *text;                     // na PSRAM: a RAM interna não cabe
static int textAt, textCount;
static uint32_t heard, pinged;

static void put(const uint8_t *p, int n) {
  uint8_t out[LINK_FRAME];
  Serial.write(out, link_encode(p, n, out));
}

static void take() {
  const int n = link_decode(frame, got);
  if (n <= 0 || n > PACKET_MAX) return;
  heard = millis();
  up = true;
  if (n == 1) return;  // um "estou aqui"
  const int at = (first + count++) % QUEUE;
  memcpy(packets[at], frame, n);
  lengths[at] = n;
}

// Para quando a fila enche: o resto espera no buffer da serial.
static void pump() {
  if (!text) text = (char *)ps_malloc(TEXT);
  while (count < QUEUE && Serial.available()) {
    const uint8_t b = Serial.read();
    if (!b) {
      if (inFrame && got) take(), inFrame = false;
      else inFrame = true;
      got = 0;
    } else if (inFrame) {
      if (got == (int)sizeof frame) inFrame = false, got = 0;
      else frame[got++] = b;
    } else if (text && textCount < TEXT) {
      text[(textAt + textCount++) % TEXT] = b;
    }
  }
  const uint32_t now = millis();
  if (up && now - heard > LINK_LOST_MS) up = false;
  if (now - pinged >= LINK_PING_MS) {
    static const uint8_t ping = LINK_PING;
    pinged = now;
    put(&ping, 1);
  }
}

// O que veio fora dos quadros, um caractere por vez; -1 = nada.
int uartText() {
  pump();
  if (!text || !textCount) return -1;
  const char c = text[textAt];
  textAt = (textAt + 1) % TEXT;
  textCount--;
  return (uint8_t)c;
}

void bleBegin() {}

BleState bleState() {
  pump();
  return up ? BleState::Connected : BleState::Searching;
}

void bleRedial() { up = false; }

int bleSend(const uint8_t *packet, int len) {
  if (!up || len > LINK_PACKET) return 0;
  put(packet, len);
  return 1;
}

int bleReceive(uint8_t *packet, int max) {
  pump();
  if (!count || lengths[first] > max) return 0;
  const int n = lengths[first];
  memcpy(packet, packets[first], n);
  first = (first + 1) % QUEUE;
  count--;
  return n;
}
#endif
