#pragma once
#include "Arduino.h"
class File {
  public:
    size_t write(const uint8_t* buf, size_t size);
    size_t read(uint8_t* buf, size_t size);
    size_t size();
    size_t print(const char* s);
    void close();
    operator bool() const;
};
class LittleFSClass {
  public:
    bool begin(bool formatOnFail = false);
    bool exists(const char* path);
    File open(const char* path, const char* mode);
};
extern LittleFSClass LittleFS;
