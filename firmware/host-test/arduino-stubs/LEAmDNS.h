#pragma once
#include <stdint.h>
// arduino-pico's mDNS responder (ESP8266's LEAmDNS), as far as vein-runner uses it.
class MDNSResponder {
  public:
    bool begin(const char* name);
    void* addService(const char* service, const char* proto, uint16_t port);
    bool addServiceTxt(const char* service, const char* proto, const char* key, const char* value);
    bool update();
};
extern MDNSResponder MDNS;
