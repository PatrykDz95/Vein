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

static uint32_t direct_crc;  // of what vein_store_direct_put has written so far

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

// The header's sector is erased first and written last: power lost halfway leaves no program, never
// half of one.
bool vein_store_direct_begin(uint32_t len) {
    vein_store_release();
    direct_crc = 0;
    return part != nullptr && len <= max_len && esp_partition_erase_range(part, 0, SECTOR) == ESP_OK;
}

bool vein_store_direct_put(uint32_t at, const uint8_t* bytes, uint32_t len) {
    // Sectors are erased as they are reached; `first` is the first one that begins in this piece.
    uint32_t first = (at + SECTOR - 1) & ~(SECTOR - 1);
    uint32_t end = (at + len + SECTOR - 1) & ~(SECTOR - 1);
    if (first < end && esp_partition_erase_range(part, DATA_OFFSET + first, end - first) != ESP_OK) return false;
    direct_crc = vp_crc32(direct_crc, bytes, len);
    return esp_partition_write(part, DATA_OFFSET + at, bytes, len) == ESP_OK;
}

const uint8_t* vein_store_direct_end(uint32_t len) {
    Header h = {MAGIC, len, direct_crc, 0};
    if (esp_partition_write(part, 0, &h, sizeof h) != ESP_OK) return nullptr;
    uint32_t mapped_len = 0;
    const uint8_t* p = vein_store_program(&mapped_len);
    return mapped_len == len ? p : nullptr;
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

bool vein_store_works() { return part != nullptr; }

#elif defined(ARDUINO_ARCH_RP2040)
// ---- RP2040 and RP2350: the flash set aside for a file system, as raw sectors ----
//
// Flash is mapped into memory there, so a program runs from where it is saved and takes no RAM,
// which a Pico is short of. The first sector holds the program's header, the program follows,
// and the last sector holds the Wi-Fi settings.

#include <hardware/flash.h>

#if defined(__FREERTOS)
#error "vein-runner saves programs with interrupts off, which FreeRTOS cannot take: choose Tools > Operating System: None"
#endif

extern "C" uint8_t _FS_start, _FS_end;  // from the core's linker script (Tools > Flash Size)

namespace {
struct Header {
    uint32_t magic;
    uint32_t len;
    uint32_t crc;
    uint32_t reserved;
};
const uint32_t MAGIC = 0x50494556u;       // "VEIP"
const uint32_t WIFI_MAGIC = 0x46494556u;  // "VEIF"
const uint32_t SECTOR = FLASH_SECTOR_SIZE;
bool flash_ok;

const uint8_t* store() { return &_FS_start; }
const uint8_t* wifi_sector() { return &_FS_end - SECTOR; }
uint32_t offset_of(const uint8_t* at) { return (uint32_t)((uintptr_t)at - (uintptr_t)XIP_BASE); }

// Nothing may read flash, code included, while it is erased or written: interrupts off and the
// other core parked, a sector at a time so that USB and Wi-Fi are served in between.
void erase(const uint8_t* at) {
    noInterrupts();
    rp2040.idleOtherCore();
    flash_range_erase(offset_of(at), SECTOR);
    rp2040.resumeOtherCore();
    interrupts();
}

// `bytes` must be in RAM. The last page is filled up with 0xFF.
void write(const uint8_t* at, const uint8_t* bytes, uint32_t len) {
    static uint8_t page[FLASH_PAGE_SIZE];
    for (uint32_t done = 0; done < len; done += FLASH_PAGE_SIZE) {
        uint32_t n = len - done < FLASH_PAGE_SIZE ? len - done : FLASH_PAGE_SIZE;
        memset(page, 0xFF, sizeof page);
        memcpy(page, bytes + done, n);
        noInterrupts();
        rp2040.idleOtherCore();
        flash_range_program(offset_of(at + done), page, FLASH_PAGE_SIZE);
        rp2040.resumeOtherCore();
        interrupts();
    }
}
}

bool vein_store_begin(uint32_t max_program) {
    // The header's sector, the program, the Wi-Fi settings' sector. With a small file system area
    // (Tools > Flash Size) a program too long for it runs from RAM, until the next reset.
    uint32_t size = (uint32_t)(&_FS_end - &_FS_start);
    flash_ok = size >= 3 * SECTOR;
    max_len = flash_ok && size - 2 * SECTOR < max_program ? size - 2 * SECTOR : max_program;
    return flash_ok;
}

const uint8_t* vein_store_program(uint32_t* len) {
    if (!flash_ok) return nullptr;
    Header h;
    memcpy(&h, store(), sizeof h);
    if (h.magic != MAGIC || h.len == 0 || h.len > max_len) return nullptr;
    const uint8_t* program = store() + SECTOR;
    if (vp_crc32(0, program, h.len) != h.crc) return nullptr;
    *len = h.len;
    return program;
}

// The header's sector is erased first and written last: power lost halfway leaves no program, never
// half of one.
bool vein_store_direct_begin(uint32_t len) {
    vein_store_release();
    direct_crc = 0;
    if (!flash_ok || len > max_len) return false;
    erase(store());
    return true;
}

// Pieces start on a page (256 bytes), which is what the flash writes at once.
bool vein_store_direct_put(uint32_t at, const uint8_t* bytes, uint32_t len) {
    if (at % FLASH_PAGE_SIZE != 0) return false;
    // Sectors are erased as they are reached; `first` is the first one that begins in this piece.
    uint32_t first = (at + SECTOR - 1) & ~(SECTOR - 1);
    for (uint32_t s = first; s < at + len; s += SECTOR) erase(store() + SECTOR + s);
    direct_crc = vp_crc32(direct_crc, bytes, len);
    write(store() + SECTOR + at, bytes, len);
    return true;
}

const uint8_t* vein_store_direct_end(uint32_t len) {
    Header h = {MAGIC, len, direct_crc, 0};
    write(store(), (const uint8_t*)&h, sizeof h);
    uint32_t written = 0;
    const uint8_t* program = vein_store_program(&written);
    return written == len ? program : nullptr;
}

void vein_store_release() {
    free_ram();
}

bool vein_store_save_wifi(const char* ssid, const char* pass) {
    uint8_t buf[256];
    size_t ssid_len = strlen(ssid) + 1, pass_len = strlen(pass) + 1;
    Header h = {WIFI_MAGIC, (uint32_t)(ssid_len + pass_len), 0, 0};
    if (!flash_ok || sizeof h + h.len > sizeof buf) return false;
    memcpy(buf + sizeof h, ssid, ssid_len);
    memcpy(buf + sizeof h + ssid_len, pass, pass_len);
    h.crc = vp_crc32(0, buf + sizeof h, h.len);
    memcpy(buf, &h, sizeof h);
    erase(wifi_sector());
    write(wifi_sector(), buf, sizeof h + h.len);
    return memcmp(wifi_sector(), buf, sizeof h + h.len) == 0;
}

bool vein_store_wifi(char* ssid, size_t ssid_cap, char* pass, size_t pass_cap) {
    if (!flash_ok) return false;
    Header h;
    memcpy(&h, wifi_sector(), sizeof h);
    const char* text = (const char*)wifi_sector() + sizeof h;
    if (h.magic != WIFI_MAGIC || h.len < 2 || h.len > 256 - sizeof h) return false;
    if (vp_crc32(0, (const uint8_t*)text, h.len) != h.crc) return false;
    // Two C strings, one after the other; the CRC says they are as save_wifi wrote them.
    size_t ssid_len = strlen(text), pass_len = strlen(text + ssid_len + 1);
    if (ssid_len == 0 || ssid_len >= ssid_cap || pass_len >= pass_cap) return false;
    strcpy(ssid, text);
    strcpy(pass, text + ssid_len + 1);
    return true;
}

bool vein_store_works() { return flash_ok; }

#else
// ---- other boards: nothing survives a reset ----

bool vein_store_begin(uint32_t max_program) {
    max_len = max_program;
    return false;
}

const uint8_t* vein_store_program(uint32_t*) { return nullptr; }

bool vein_store_direct_begin(uint32_t) { return false; }

bool vein_store_direct_put(uint32_t, const uint8_t*, uint32_t) { return false; }

const uint8_t* vein_store_direct_end(uint32_t) { return nullptr; }

void vein_store_release() { free_ram(); }

bool vein_store_save_wifi(const char*, const char*) { return false; }

bool vein_store_wifi(char*, size_t, char*, size_t) { return false; }

bool vein_store_works() { return false; }

#endif

// ---- every board ----

const uint8_t* vein_store_adopt(uint8_t* bytes, uint32_t len, bool* saved) {
    const uint8_t* program = nullptr;
    if (vein_store_direct_begin(len) && vein_store_direct_put(0, bytes, len)) program = vein_store_direct_end(len);
    *saved = program != nullptr;
    if (*saved) {
        free(bytes);
        return program;
    }
    ram_program = bytes;
    return bytes;
}
