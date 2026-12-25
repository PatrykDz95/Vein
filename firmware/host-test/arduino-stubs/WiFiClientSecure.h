#pragma once
// WiFiClientSecure as arduino-esp32 3.x (mbedTLS) and arduino-pico (BearSSL) declare the calls
// vein-runner uses, for the syntax checks only.
#include "WiFi.h"
#if defined(ESP32)
class WiFiClientSecure : public WiFiClient {
  public:
    WiFiClientSecure();
    virtual ~WiFiClientSecure();
    void setCACert(const char* rootCA);
    void setHandshakeTimeout(unsigned long handshake_timeout);
    int connect(const char* host, uint16_t port);
    int connect(const char* host, uint16_t port, int32_t timeout_ms);
    int lastError(char* buf, const size_t size);
};
#else
namespace BearSSL {
class X509List {
  public:
    X509List(const char* pemCert);
    size_t getCount();
};
class WiFiClientSecure : public WiFiClient {
  public:
    WiFiClientSecure();
    virtual ~WiFiClientSecure();
    void setTrustAnchors(const X509List* ta);
    int connect(const char* name, uint16_t port);
    int connect(const char* name, uint16_t port, int32_t timeout_s);
    static void setTLSConnectTimeout(int ms);
    int getLastSSLError(char* dest = nullptr, size_t len = 0);
};
}  // namespace BearSSL
#endif
