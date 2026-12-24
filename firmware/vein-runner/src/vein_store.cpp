// See vein_store.h.
#include "vein_store.h"

#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#include "vein_proto.h"
}

static uint32_t max_len;
static uint8_t* ram_program;  // a program read into RAM or one that could not be saved

static void free_ram() {
    free(ram_program);
    ram_program = nullptr;
}

#if defined(ESP32)
// ---- ESP32: a raw flash partition, mapped; NVS for Wi-Fi ----

#include <Preferences.h>
#include <esp_partition.h>

namespace {
// The partition starts with this header; the program follows at DATA_OFFSET, a sector further.
struct Header {
    uint32_t magic;
    uint32_t len;
    uint32_t crc;
    uint32_t reserved;
};
const uint32_t MAGIC = 0x50494556u;  // "VEIP"
const uint32_t SECTOR = 4096;
const uint32_t DATA_OFFSET = SECTOR;

const esp_partition_t* part;
esp_partition_mmap_handle_t map_handle;
bool mapped;
}

static void unmap() {
    if (mapped) esp_partition_munmap(map_handle);
    mapped = false;
}

bool vein_store_begin(uint32_t max_program) {
    max_len = max_program;
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
    if (part != nullptr && part->size < DATA_OFFSET + max_program) part = nullptr;
    return part != nullptr;
}

const uint8_t* vein_store_program(uint32_t* len) {
    if (part == nullptr) return nullptr;
    unmap();
    Header h;
    if (esp_partition_read(part, 0, &h, sizeof h) != ESP_OK) return nullptr;
    if (h.magic != MAGIC || h.len == 0 || h.len > max_len) return nullptr;
    const void* p = nullptr;
    if (esp_partition_mmap(part, DATA_OFFSET, h.len, ESP_PARTITION_MMAP_DATA, &p, &map_handle) != ESP_OK) return nullptr;
    mapped = true;
    if (vp_crc32(0, (const uint8_t*)p, h.len) != h.crc) {
        unmap();
        return nullptr;
    }
    *len = h.len;
    return (const uint8_t*)p;
}

static bool save(const uint8_t* bytes, uint32_t len) {
    if (part == nullptr) return false;
    unmap();
    uint32_t span = (DATA_OFFSET + len + SECTOR - 1) & ~(SECTOR - 1);
    // Erased first, the header written last: power lost halfway leaves no program, never half of one.
    if (esp_partition_erase_range(part, 0, span) != ESP_OK) return false;
    if (esp_partition_write(part, DATA_OFFSET, bytes, len) != ESP_OK) return false;
    Header h = {MAGIC, len, vp_crc32(0, bytes, len), 0};
    return esp_partition_write(part, 0, &h, sizeof h) == ESP_OK;
}

const uint8_t* vein_store_adopt(uint8_t* bytes, uint32_t len, bool* saved) {
    vein_store_release();
    *saved = save(bytes, len);
    if (*saved) {
        uint32_t mapped_len = 0;
        const uint8_t* p = vein_store_program(&mapped_len);
        if (p != nullptr && mapped_len == len) {
            free(bytes);
            return p;
        }
    }
    ram_program = bytes;
    return bytes;
}

void vein_store_release() {
    unmap();
    free_ram();
}

bool vein_store_save_wifi(const char* ssid, const char* pass) {
    Preferences prefs;
    if (!prefs.begin("vein", false)) return false;
    bool ok = prefs.putString("ssid", ssid) > 0;
    prefs.putString("pass", pass);
    prefs.end();
    return ok;
}

bool vein_store_wifi(char* ssid, size_t ssid_cap, char* pass, size_t pass_cap) {
    Preferences prefs;
    if (!prefs.begin("vein", true)) return false;
    String s = prefs.getString("ssid", "");
    String p = prefs.getString("pass", "");
    prefs.end();
    if (s.length() == 0 || s.length() >= ssid_cap || p.length() >= pass_cap) return false;
    strcpy(ssid, s.c_str());
    strcpy(pass, p.c_str());
    return true;
}

const char* vein_store_kind() {
    return part != nullptr ? "flash partition" : "none";
}

#elif defined(ARDUINO_ARCH_RP2040)
// ---- RP2040: LittleFS files ----

#include <LittleFS.h>

namespace {
const char PROGRAM_PATH[] = "/vein.wasm";
const char WIFI_PATH[] = "/wifi.txt";
bool fs_ok;
}

bool vein_store_begin(uint32_t max_program) {
    max_len = max_program;
    fs_ok = LittleFS.begin();
    return fs_ok;
}

const uint8_t* vein_store_program(uint32_t* len) {
    if (!fs_ok || !LittleFS.exists(PROGRAM_PATH)) return nullptr;
    File f = LittleFS.open(PROGRAM_PATH, "r");
    if (!f) return nullptr;
    size_t size = f.size();
    uint8_t* bytes = size > 0 && size <= max_len ? (uint8_t*)malloc(size) : nullptr;
    bool ok = bytes != nullptr && f.read(bytes, size) == size;
    f.close();
    if (!ok) {
        free(bytes);
        return nullptr;
    }
    free_ram();
    ram_program = bytes;
    *len = (uint32_t)size;
    return bytes;
}

const uint8_t* vein_store_adopt(uint8_t* bytes, uint32_t len, bool* saved) {
    vein_store_release();
    *saved = false;
    if (fs_ok) {
        File f = LittleFS.open(PROGRAM_PATH, "w");
        if (f) {
            *saved = f.write(bytes, len) == len;
            f.close();
        }
    }
    ram_program = bytes;
    return bytes;
}

void vein_store_release() {
    free_ram();
}

bool vein_store_save_wifi(const char* ssid, const char* pass) {
    if (!fs_ok) return false;
    File f = LittleFS.open(WIFI_PATH, "w");
    if (!f) return false;
    f.print(ssid);
    f.print("\n");
    f.print(pass);
    f.print("\n");
    f.close();
    return true;
}

bool vein_store_wifi(char* ssid, size_t ssid_cap, char* pass, size_t pass_cap) {
    if (!fs_ok || !LittleFS.exists(WIFI_PATH)) return false;
    File f = LittleFS.open(WIFI_PATH, "r");
    if (!f) return false;
    char buf[200];
    size_t n = f.read((uint8_t*)buf, sizeof buf - 1);
    f.close();
    buf[n] = 0;
    char* p = strchr(buf, '\n');
    if (!p) return false;
    *p++ = 0;
    char* end = strchr(p, '\n');
    if (end) *end = 0;
    if (strlen(buf) == 0 || strlen(buf) >= ssid_cap || strlen(p) >= pass_cap) return false;
    strcpy(ssid, buf);
    strcpy(pass, p);
    return true;
}

const char* vein_store_kind() {
    return fs_ok ? "LittleFS" : "none";
}

#else
// ---- other boards: nothing survives a reset ----

bool vein_store_begin(uint32_t max_program) {
    max_len = max_program;
    return false;
}

const uint8_t* vein_store_program(uint32_t*) { return nullptr; }

const uint8_t* vein_store_adopt(uint8_t* bytes, uint32_t, bool* saved) {
    vein_store_release();
    *saved = false;
    ram_program = bytes;
    return bytes;
}

void vein_store_release() { free_ram(); }

bool vein_store_save_wifi(const char*, const char*) { return false; }

bool vein_store_wifi(char*, size_t, char*, size_t) { return false; }

const char* vein_store_kind() { return "none"; }

#endif
