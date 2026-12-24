#pragma once
#include <stdint.h>
class MDNSResponder {
  public:
    bool begin(const char* name);
    void addService(const char* service, const char* proto, uint16_t port);
    bool addServiceTxt(const char* service, const char* proto, const char* key, const char* value);
};
extern MDNSResponder MDNS;
