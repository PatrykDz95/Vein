// For the network test only (build.sh): stands in for the sketch's WiFi object with the network
// card QEMU gives an ESP32. Everything above it is the real thing: lwIP, the Arduino core's
// NetworkClient, NetworkServer and mDNS, mbedTLS, and all of vein-runner's code. And for Wire, as
// QEMU has no such sensors.
#pragma once
#include <Network.h>
#include <WiFi.h>
#include <Wire.h>

class EmuWifi {
public:
    struct Sta {
        bool begin() { return true; }
        bool connect(const char* ssid, const char* pass);
    } STA;
    void mode(int) {}
    wl_status_t status();
    bool disconnect();
    // Three access points, two of them of one network.
    int scanNetworks() { return 3; }
    void scanDelete() {}
    String SSID(int i) { return i < 2 ? "VEIN home" : "caf\xC3\xA9"; }
    int RSSI(int i) { return -40 - 10 * i; }
    wifi_auth_mode_t encryptionType(int i) { return i < 2 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN; }
    IPAddress localIP();
    uint8_t* macAddress(uint8_t* mac);
    int hostByName(const char* name, IPAddress& ip) { return Network.hostByName(name, ip); }
};

extern EmuWifi emu_wifi;
#define WiFi emu_wifi

// A BME280 at 0x76 (22.41 C, 1003 hPa) and a display at 0x3C that takes what it is sent, so that the
// weather examples run to the end.
class EmuWire {
public:
    void setBufferSize(size_t) {}
    void begin() {}
    void end() {}
    void beginTransmission(uint8_t addr);
    size_t write(const uint8_t* bytes, size_t len);
    uint8_t endTransmission(bool stop = true);
    size_t requestFrom(uint8_t addr, size_t len);
    int read();

private:
    uint8_t to = 0, at = 0;
    bool first = true;
};

extern EmuWire emu_wire;
#define Wire emu_wire
