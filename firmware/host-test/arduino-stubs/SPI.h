#pragma once
#include "Arduino.h"
#define MSBFIRST 1
#define SPI_MODE0 0
#define SPI_MODE1 1
#define SPI_MODE2 2
#define SPI_MODE3 3
class SPISettings {
  public:
    SPISettings(uint32_t clock, uint8_t bitOrder, uint8_t dataMode);
};
class SPIClass {
  public:
    void end();
    void begin();
    void beginTransaction(SPISettings settings);
    uint8_t transfer(uint8_t data);
    void endTransaction();
};
extern SPIClass SPI;
