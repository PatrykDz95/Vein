#pragma once
#include "Arduino.h"
class TwoWire {
  public:
    void end();
    size_t setBufferSize(size_t size);
    bool begin();
    void beginTransmission(uint8_t address);
    size_t write(const uint8_t* data, size_t len);
    uint8_t endTransmission(bool sendStop = true);
    size_t requestFrom(uint8_t address, size_t quantity);
    int read();
};
extern TwoWire Wire;
