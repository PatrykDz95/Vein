#pragma once
#include "Arduino.h"
class TwoWire {
  public:
    void end();
    bool begin();
    void beginTransmission(uint8_t address);
    size_t write(const uint8_t* data, size_t len);
    uint8_t endTransmission(bool sendStop);
    uint8_t requestFrom(uint8_t address, uint8_t quantity);
    int read();
};
extern TwoWire Wire;
