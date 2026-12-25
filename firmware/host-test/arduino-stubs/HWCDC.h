#pragma once
// arduino-esp32's USB Serial/JTAG port, for the syntax checks only.
#include "Arduino.h"
class HWCDC : public Stream {
  public:
    void begin(unsigned long baud = 0);
    size_t setRxBufferSize(size_t);
    size_t setTxBufferSize(size_t);
    void setTxTimeoutMs(uint32_t timeout);
    operator bool() const;
    int available() override;
    int read() override;
    size_t write(uint8_t b) override;
    size_t write(const uint8_t* buf, size_t len) override;
    void flush() override;
};
