#pragma once
// WiFiClientSecure as arduino-esp32 3.x (mbedTLS) and arduino-pico (BearSSL) declare the calls
// vein-runner uses, for the syntax checks only.
#include "WiFi.h"
#if defined(ESP32)
#include <memory>
struct mbedtls_x509_time { int year, mon, day, hour, min, sec; };
struct mbedtls_x509_crt { mbedtls_x509_time valid_from, valid_to; };
struct mbedtls_ssl_config {};
#define MBEDTLS_X509_BADCERT_EXPIRED 0x01
#define MBEDTLS_X509_BADCERT_FUTURE 0x0200
void mbedtls_ssl_conf_verify(mbedtls_ssl_config* conf, int (*f_vrfy)(void*, mbedtls_x509_crt*, int, uint32_t*), void* p_vrfy);
struct sslclient_context { mbedtls_ssl_config ssl_conf; int last_error; };
int ssl_starttls_handshake(sslclient_context* ssl_client);
class WiFiClientSecure : public WiFiClient {
  public:
    WiFiClientSecure();
    virtual ~WiFiClientSecure();
    void setCACert(const char* rootCA);
    void setHandshakeTimeout(unsigned long handshake_timeout);
    int connect(const char* host, uint16_t port);
    int connect(const char* host, uint16_t port, int32_t timeout_ms);
    void setPlainStart();

  protected:
    std::shared_ptr<sslclient_context> sslclient;
    bool _stillinPlainStart;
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
