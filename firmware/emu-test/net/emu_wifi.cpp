#include "emu_wifi.h"
#undef WiFi
#undef Wire
#include <esp_eth.h>
#include <esp_eth_netif_glue.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <sys/time.h>

extern "C" esp_eth_mac_t* esp_eth_mac_new_openeth(const eth_mac_config_t* config);

EmuWifi emu_wifi;
static esp_netif_t* card = nullptr;

// Looks at the free memory every millisecond, for the low points between the runner's own looks, such as
// inside a TLS handshake.
static void watch_memory(void*) {
    size_t lowest = SIZE_MAX, told = SIZE_MAX;
    for (int i = 1;; i++) {
        size_t now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (now < lowest) lowest = now;
        if (i % 2000 == 0) {
            if (lowest != told) Serial.printf("emu: lowest free memory in 2 s: %u bytes\n", (unsigned)lowest);
            told = lowest;
            lowest = SIZE_MAX;
        }
        vTaskDelay(1);
    }
}

static unsigned long up_from;
static bool left;  // the network, or never on one

bool EmuWifi::disconnect() {
    left = true;
    return true;
}

wl_status_t EmuWifi::begin(const char* ssid, const char*) {
    left = false;
    // A network that takes its time, as after a power cut that restarts the router too.
    up_from = strcmp(ssid, "slow") == 0 ? millis() + 20000 : 0;
    if (card) {  // the last check, after all the others
        // The runner reaches into mbedTLS and lwIP to get memory back: see that it left the heap whole.
        if (!heap_caps_check_integrity(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, true)) Serial.println("CORRUPT HEAP: found by emu_wifi");
        else Serial.println("emu: the heap is whole");
        return status();
    }
    xTaskCreate(watch_memory, "watch", 3072, nullptr, 20, nullptr);
    Network.begin();
#ifdef EMU_EPOCH
    const timeval now = {EMU_EPOCH, 0};  // as if NTP had answered: a certificate's dates need the time
    settimeofday(&now, nullptr);
#endif
    // The Wi-Fi driver's own buffers and task, which are most of what it takes from a program:
    // set up as WiFi.begin() would, though never started, as QEMU has no radio.
    size_t before = ESP.getFreeHeap();
    wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    wifi.nvs_enable = false;  // as the core's wifiLowLevelInit
    wifi.static_tx_buf_num = 0;
    wifi.dynamic_tx_buf_num = 32;
    wifi.tx_buf_type = 1;
    wifi.cache_tx_buf_num = 4;
    wifi.static_rx_buf_num = 4;
    wifi.dynamic_rx_buf_num = 32;
    esp_err_t err = esp_wifi_init(&wifi);
    Serial.printf("emu: esp_wifi_init %d took %u bytes\n", (int)err, (unsigned)(before - ESP.getFreeHeap()));

    esp_netif_config_t config = ESP_NETIF_DEFAULT_ETH();
    card = esp_netif_new(&config);
    eth_mac_config_t mac = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy = ETH_PHY_DEFAULT_CONFIG();
    phy.autonego_timeout_ms = 100;
    phy.reset_gpio_num = -1;
    esp_eth_config_t eth = ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mac), esp_eth_phy_new_generic(&phy));
    esp_eth_handle_t handle = nullptr;
    ESP_ERROR_CHECK(esp_eth_driver_install(&eth, &handle));
    ESP_ERROR_CHECK(esp_netif_attach(card, esp_eth_new_netif_glue(handle)));
    ESP_ERROR_CHECK(esp_eth_start(handle));
    return WL_DISCONNECTED;
}

wl_status_t EmuWifi::status() {
    esp_netif_ip_info_t ip;
    if (left) return WL_DISCONNECTED;
    if (up_from != 0 && (long)(millis() - up_from) < 0) return WL_DISCONNECTED;
    if (!card || esp_netif_get_ip_info(card, &ip) != ESP_OK || ip.ip.addr == 0) return WL_DISCONNECTED;
    return WL_CONNECTED;
}

IPAddress EmuWifi::localIP() {
    esp_netif_ip_info_t ip = {};
    if (card) esp_netif_get_ip_info(card, &ip);
    return IPAddress(ip.ip.addr);
}

uint8_t* EmuWifi::macAddress(uint8_t* mac) {
    if (card) esp_netif_get_mac(card, mac);
    return mac;
}

// ---- the sensor and the display ----

EmuWire emu_wire;
static uint8_t bme[256];

static void bme_begin() {
    // Calibration words and a measurement, as in firmware/host-test/sim_board.c.
    static const int16_t words[12] = {27504, 26435, -1000, (int16_t)36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000};
    static const uint8_t humidity[7] = {0x6A, 0x01, 0x00, 0x13, 0x29, 0x03, 30};
    static const uint8_t raw[8] = {0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x75, 0x30};
    for (int i = 0; i < 12; i++) {
        bme[0x88 + 2 * i] = (uint16_t)words[i] & 0xFF;
        bme[0x89 + 2 * i] = (uint16_t)words[i] >> 8;
    }
    bme[0xA1] = 75;
    bme[0xD0] = 0x60;
    memcpy(&bme[0xE1], humidity, sizeof humidity);
    memcpy(&bme[0xF7], raw, sizeof raw);
}

void EmuWire::beginTransmission(uint8_t addr) {
    if (bme[0xD0] == 0) bme_begin();
    to = addr;
    first = true;
}

size_t EmuWire::write(const uint8_t* bytes, size_t len) {
    if (to != 0x76) return len;
    for (size_t i = 0; i < len; i++) {
        if (first) at = bytes[i];
        first = false;
    }
    return len;
}

uint8_t EmuWire::endTransmission(bool) { return to == 0x76 || to == 0x3C ? 0 : 2; }

size_t EmuWire::requestFrom(uint8_t addr, size_t len) {
    to = addr;
    return addr == 0x76 ? len : 0;
}

int EmuWire::read() { return bme[at++]; }
