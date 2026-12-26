#pragma once
#include "Arduino.h"
#define WL_CONNECTED 3
#define WL_CONNECT_FAILED 4
#define WIFI_AUTH_OPEN 0
#define ENC_TYPE_NONE 7
#define WIFI_OFF 0
#define WIFI_STA 1
class IPAddress {
  public:
    String toString() const;
};
class WiFiClient : public Stream {
  public:
    int connect(IPAddress ip, uint16_t port);
    int connect(IPAddress ip, uint16_t port, int32_t timeout_ms);  // arduino-esp32's NetworkClient
    int available() override;
    int read() override;
    int read(uint8_t* buf, size_t size);
    size_t write(uint8_t b) override;
    size_t write(const uint8_t* buf, size_t len) override;
    void flush() override;
    uint8_t connected();
    virtual void stop();
    void setTimeout(unsigned long ms);
    operator bool();
};
class WiFiServer {
  public:
    WiFiServer(uint16_t port);
    void begin();
    WiFiClient available();
    WiFiClient accept();
};
class STAClass {
  public:
    bool begin(bool tryConnect = false);
    bool connect(const char* ssid, const char* pass);
};
class WiFiClass {
  public:
    STAClass STA;
    uint8_t* macAddress(uint8_t* mac);
    int status();
    bool mode(int m);
    int begin(const char* ssid, const char* pass);
    bool disconnect();
    int scanNetworks();
    void scanDelete();
    String SSID(uint8_t i);
    int RSSI(uint8_t i);
    int encryptionType(uint8_t i);
    IPAddress localIP();
    int hostByName(const char* host, IPAddress& ip);
};
extern WiFiClass WiFi;
#if !defined(ESP32)
// arduino-pico's SNTP client.
class NTPClass {
  public:
    bool begin(const char* server1, const char* server2, int timeout = 3600);
    bool begin(IPAddress server, int timeout = 3600);
};
extern NTPClass NTP;
#endif
