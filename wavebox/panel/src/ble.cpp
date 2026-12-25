#ifndef PEDAL_UART   // pelo cabo: uart.cpp
#include "ble.h"

#include <Arduino.h>
#include <NimBLEDevice.h>

static const NimBLEUUID SERVICE((uint16_t)0x0809);
static const NimBLEUUID EDITOR((uint16_t)0xaf40);
static const char *NAME_PREFIX = "GP-150";
static constexpr uint32_t RETRY_MS = 2000;
static constexpr int PACKET_MAX = 180;

struct Packet {
  uint8_t len;
  uint8_t data[PACKET_MAX];
};

static NimBLEClient *client;
static NimBLERemoteCharacteristic *editor;
static NimBLEAddress target;
static QueueHandle_t received;
static volatile bool found;
static volatile BleState state = BleState::Searching;

// O endereço da pedaleira muda a cada vez que ela liga, por isso a busca é
// sempre pelo nome, nunca por um endereço guardado.
class ScanEvents : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *d) override {
    if (found || d->getName().rfind(NAME_PREFIX, 0) != 0) return;
    target = d->getAddress();
    found = true;
    NimBLEDevice::getScan()->stop();
  }
};

class ClientEvents : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient *, int reason) override {
    Serial.printf("BLE: desconectado (%d)\n", reason);
    state = BleState::Searching;
  }
};

static ScanEvents scanEvents;
static ClientEvents clientEvents;

static void onNotify(NimBLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
  Packet p;
  if (len > sizeof p.data) return;
  p.len = len;
  memcpy(p.data, data, len);
  if (xQueueSend(received, &p, 0) != pdTRUE) Serial.println("BLE: fila cheia");
}

// connect() bloqueia por alguns segundos: roda em tarefa própria para a tela
// não travar.
static void connectTask(void *) {
  for (;;) {
    if (state == BleState::Connected) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (!found) {
      NimBLEScan *scan = NimBLEDevice::getScan();
      if (!scan->isScanning()) scan->start(0);
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    state = BleState::Connecting;
    editor = nullptr;
    xQueueReset(received);
    if (client->connect(target)) {
      NimBLERemoteService *service = client->getService(SERVICE);
      if (service) editor = service->getCharacteristic(EDITOR);
    }
    found = false;
    if (editor && editor->subscribe(true, onNotify) && client->isConnected()) {
      Serial.printf("BLE: conectado, MTU %d\n", client->getMTU());
      state = BleState::Connected;
      if (!client->isConnected()) state = BleState::Searching;
    } else {
      Serial.println("BLE: falha ao conectar, ou sem o canal do editor");
      if (client->isConnected()) client->disconnect();
      vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
      state = BleState::Searching;
    }
  }
}

void bleBegin() {
  received = xQueueCreate(40, sizeof(Packet));  // a lista de presets chega em 34; as posições dos efeitos, em 51
  NimBLEDevice::init("WT32-SC01");
  NimBLEDevice::setMTU(247);
  client = NimBLEDevice::createClient();
  client->setClientCallbacks(&clientEvents, false);
  client->setConnectTimeout(5000);
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanEvents);
  scan->setActiveScan(true);  // o nome pode vir só na resposta à busca
  xTaskCreatePinnedToCore(connectTask, "ble", 6144, nullptr, 1, nullptr, 0);
}

BleState bleState() { return state; }

void bleRedial() {
  if (state == BleState::Connected) client->disconnect();
}

int bleSend(const uint8_t *packet, int len) {
  return state == BleState::Connected && editor->writeValue(packet, len, false);
}

int bleReceive(uint8_t *packet, int max) {
  Packet p;
  if (xQueueReceive(received, &p, 0) != pdTRUE || p.len > max) return 0;
  memcpy(packet, p.data, p.len);
  return p.len;
}
#endif
