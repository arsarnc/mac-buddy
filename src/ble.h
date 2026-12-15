#pragma once
#include <Arduino.h>
#include "mac.h"

// Bluetooth LE link to the Mac: the same line protocol as USB, over a UART-style GATT service.
// The Mac writes to RX; the board answers on TX (notify). Both need an encrypted, authenticated
// link: the first time, the board shows a 6-digit code that the Mac asks the user to type.

#define BLE_NAME "Mac Buddy"
#define BLE_SERVICE "6e400001-b5a3-f393-e0a9-4d41430b0001"
#define BLE_RX "6e400002-b5a3-f393-e0a9-4d41430b0001"  // Mac -> board (write without response)
#define BLE_TX "6e400003-b5a3-f393-e0a9-4d41430b0001"  // board -> Mac (notify)

void bleBegin();
size_t bleAvailable();
size_t bleRead(uint8_t *dst, size_t max);
void bleWrite(const char *s);  // one line, already ending in \n
bool bleConnected();           // a Mac is connected and the link is encrypted
extern volatile uint32_t blePasskey;  // nonzero while pairing: show it on screen
