#include "ble.h"
#include <NimBLEDevice.h>
#include <freertos/stream_buffer.h>

volatile uint32_t blePasskey = 0;
static volatile bool secure = false;
static volatile uint16_t connHandle = 0xffff;
static NimBLECharacteristic *tx = nullptr;
// Bytes the Mac wrote, waiting for the main loop. One writer (the BLE task), one reader (loop).
static StreamBufferHandle_t rxBuf = nullptr;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, ble_gap_conn_desc *desc) override {
    connHandle = desc->conn_handle;
    secure = desc->sec_state.encrypted && desc->sec_state.authenticated;
    // Ask the Mac for a short connection interval (7.5-15 ms): artwork arrives faster.
    s->updateConnParams(desc->conn_handle, 6, 12, 0, 400);
  }
  void onDisconnect(NimBLEServer *, ble_gap_conn_desc *) override {
    connHandle = 0xffff;
    secure = false;
    blePasskey = 0;
    xStreamBufferReset(rxBuf);  // drop half a line; advertising restarts on its own
  }
  uint32_t onPassKeyRequest() override {
    uint32_t k = 100000 + esp_random() % 900000;  // a fresh code each time, shown on the screen
    blePasskey = k;
    return k;
  }
  void onAuthenticationComplete(ble_gap_conn_desc *desc) override {
    blePasskey = 0;
    secure = desc->sec_state.encrypted && desc->sec_state.authenticated;
    if (!secure) NimBLEDevice::getServer()->disconnect(desc->conn_handle);
  }
};

class RxCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, ble_gap_conn_desc *desc) override {
    if (!desc->sec_state.encrypted || !desc->sec_state.authenticated) return;
    NimBLEAttValue v = c->getValue();
    xStreamBufferSend(rxBuf, v.data(), v.length(), 0);  // full: dropped (the Mac resends what matters)
  }
};

void bleBegin() {
  rxBuf = xStreamBufferCreate(24576, 1);
  NimBLEDevice::init(BLE_NAME);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  NimBLEDevice::setMTU(517);
  // Bonded, MITM-protected LE Secure Connections; the board can only display a code.
  NimBLEDevice::setSecurityAuth(true, true, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  NimBLEServer *server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  NimBLEService *svc = server->createService(BLE_SERVICE);
  NimBLECharacteristic *rx = svc->createCharacteristic(
      BLE_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC |
                  NIMBLE_PROPERTY::WRITE_AUTHEN, 512);
  rx->setCallbacks(new RxCB());
  tx = svc->createCharacteristic(BLE_TX, NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ |
                                             NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN);
  tx->setValue(FW_VERSION);
  svc->start();
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE);
  adv->setScanResponse(true);
  adv->start();
}

size_t bleAvailable() { return rxBuf ? xStreamBufferBytesAvailable(rxBuf) : 0; }

size_t bleRead(uint8_t *dst, size_t max) { return rxBuf ? xStreamBufferReceive(rxBuf, dst, max, 0) : 0; }

bool bleConnected() { return connHandle != 0xffff && secure; }

void bleWrite(const char *s) {
  if (!tx || !bleConnected()) return;
  tx->setValue((const uint8_t *)s, strlen(s));
  tx->notify();
}
