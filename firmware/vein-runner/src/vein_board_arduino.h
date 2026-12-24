// Between vein_board_arduino.cpp and vein-runner.ino.
#pragma once
#include <Arduino.h>

#if defined(ESP32) || defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W)
#define VEIN_HAS_WIFI 1
#else
#define VEIN_HAS_WIFI 0
#endif

// The TCP port vein-runner takes uploads on.
#define VEIN_UPLOAD_PORT 4242

// What arrived on the serial console or the network: VP_UPLOAD, VP_WIFI or 0, and where from.
int vein_pending_kind();
Stream* vein_pending_stream();
void vein_pending_clear();
// Starts taking uploads over the network, once Wi-Fi is up.
void vein_net_started();
