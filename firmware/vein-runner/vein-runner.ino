// vein-runner: runs Blood programs, built to WebAssembly with tools/build-mcu.sh, on an ESP32,
// a Raspberry Pi Pico or another Arduino board with enough RAM. Flash it once; after that,
// send new programs over USB, or over Wi-Fi on an ESP32 or Pico W, without reflashing.
// Wi-Fi: `tools/mcu wifi PORT SSID PASSWORD` once over USB; the board remembers it.
//
// Arduino IDE: open this folder, pick your board and port, Upload. Serial Monitor at 115200.
// On an ESP32, Tools > Partition Scheme: "Huge APP (3MB No OTA/1MB SPIFFS)" (the default is too
// small). On a Pico, choose a Flash Size with room for a filesystem so uploads survive a reset.

#include <Arduino.h>
#include <stdio.h>

#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040)
#include <LittleFS.h>
#define VEIN_HAS_FS 1
#endif

extern "C" {
#include "src/vein_abi.h"
#include "src/vein_board.h"
#include "src/vein_host.h"
#include "src/vein_proto.h"
}
#include "src/default_app.h"
#include "src/vein_board_arduino.h"

#if VEIN_HAS_WIFI
#include <WiFi.h>
#if defined(ESP32)
#include <ESPmDNS.h>
#endif
#endif

#if defined(ESP32)
#if !defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3
#error "vein-runner needs the ESP32 Arduino core 3.0 or newer (Tools > Board > Boards Manager)"
#endif
// wasm3 and the program run on the loop task. With tail calls (RISC-V: ESP32-C3, C6) a BME280
// and display program needs ~23 KB of it; without (Xtensa: ESP32, ESP32-S3) several times that.
#define VEIN_LOOP_STACK (48u * 1024u)
SET_LOOP_TASK_STACK_SIZE(VEIN_LOOP_STACK);
#define VEIN_MAX_PROGRAM (192u * 1024u)
#elif defined(ARDUINO_ARCH_RP2040)
#define VEIN_MAX_PROGRAM (128u * 1024u)
#else
#define VEIN_MAX_PROGRAM (48u * 1024u)
#endif

#define VEIN_RUNNER_VERSION "0.2.0"
#define VEIN_BAUD 115200
static const char PROGRAM_PATH[] = "/vein.wasm";
static const char WIFI_PATH[] = "/wifi.txt";

static const uint8_t* program = nullptr;
static uint32_t program_len = 0;
static uint8_t* uploaded = nullptr;  // owned by us when program points at it
static uint8_t* receiving = nullptr;
static bool fs_ok = false;
static bool finished = false;

static void say(const char* a, const char* b = "") {
    Serial.print("vein: ");
    Serial.print(a);
    Serial.println(b);
}

static unsigned long free_heap() {
#if defined(ESP32)
    return ESP.getFreeHeap();
#elif defined(ARDUINO_ARCH_RP2040)
    return rp2040.getFreeHeap();
#else
    return 0;
#endif
}

// --- uploads and settings, over serial or the network (src/vein_proto.h) ---

static int stream_read(void* ctx, uint32_t timeout_ms) {
    Stream* s = (Stream*)ctx;
    unsigned long start = millis();
    while (s->available() <= 0) {
        if (millis() - start >= timeout_ms) return -1;
        delay(1);
    }
    return s->read();
}

static void stream_write(void* ctx, const uint8_t* bytes, size_t len) {
    Stream* s = (Stream*)ctx;
    s->write(bytes, len);
    s->flush();
}

static uint8_t* upload_alloc(void*, uint32_t size) {
    free(receiving);
    receiving = (uint8_t*)malloc(size);
    return receiving;
}

static void save_program() {
#ifdef VEIN_HAS_FS
    if (!fs_ok) return;
    File f = LittleFS.open(PROGRAM_PATH, "w");
    if (!f) {
        say("could not save the program; it runs until the next reset");
        return;
    }
    f.write(program, program_len);
    f.close();
#endif
}

static void receive_upload(Stream* from) {
    vp_io io = {from, stream_read, stream_write, upload_alloc};
    uint8_t* bytes = nullptr;
    uint32_t len = 0;
    const char* err = nullptr;
    if (vp_receive(&io, VEIN_MAX_PROGRAM, &bytes, &len, &err) != 0) {
        free(receiving);
        receiving = nullptr;
        say("upload failed: ", err);
        return;
    }
    free(uploaded);
    uploaded = bytes;
    receiving = nullptr;
    program = uploaded;
    program_len = len;
    finished = false;
    save_program();
}

// --- Wi-Fi ---

static void wifi_connect(const char* ssid, const char* pass) {
#if VEIN_HAS_WIFI
    say("wifi: connecting to ", ssid);
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, pass);
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
        vb_poll();
        delay(100);
    }
    if (WiFi.status() != WL_CONNECTED) {
        say("wifi: could not connect; programs run without a network");
        return;
    }
    char line[96];
    String ip = WiFi.localIP().toString();
#if defined(ESP32)
    char name[24];
    snprintf(name, sizeof name, "vein-%06lx", (unsigned long)(ESP.getEfuseMac() & 0xFFFFFF));
    MDNS.begin(name);
    snprintf(line, sizeof line, "%s (%s.local), uploads on port %d", ip.c_str(), name, VEIN_UPLOAD_PORT);
#else
    snprintf(line, sizeof line, "%s, uploads on port %d", ip.c_str(), VEIN_UPLOAD_PORT);
#endif
    say("wifi: connected, ", line);
    vein_net_started();
#else
    (void)ssid;
    (void)pass;
    say("this board has no Wi-Fi");
#endif
}

static void wifi_start_saved() {
#if defined(VEIN_HAS_FS) && VEIN_HAS_WIFI
    if (!fs_ok || !LittleFS.exists(WIFI_PATH)) return;
    File f = LittleFS.open(WIFI_PATH, "r");
    if (!f) return;
    char buf[200];
    size_t n = f.read((uint8_t*)buf, sizeof buf - 1);
    f.close();
    buf[n] = 0;
    char* pass = strchr(buf, '\n');
    if (!pass) return;
    *pass++ = 0;
    char* end = strchr(pass, '\n');
    if (end) *end = 0;
    wifi_connect(buf, pass);
#endif
}

static void receive_wifi(Stream* from) {
    vp_io io = {from, stream_read, stream_write, upload_alloc};
    char ssid[64], pass[96];
    const char* err = nullptr;
    if (vp_receive_wifi(&io, ssid, sizeof ssid, pass, sizeof pass, &err) != 0) {
        say("wifi settings failed: ", err);
        return;
    }
#ifdef VEIN_HAS_FS
    if (fs_ok) {
        File f = LittleFS.open(WIFI_PATH, "w");
        if (f) {
            f.print(ssid);
            f.print("\n");
            f.print(pass);
            f.print("\n");
            f.close();
        }
    }
#endif
    wifi_connect(ssid, pass);
}

static void handle_pending() {
    int kind = vein_pending_kind();
    Stream* from = vein_pending_stream();
    vein_pending_clear();
    if (from == nullptr) return;
    if (kind == VP_UPLOAD) receive_upload(from);
    if (kind == VP_WIFI) receive_wifi(from);
}

static void load_program() {
#ifdef VEIN_HAS_FS
    if (fs_ok && LittleFS.exists(PROGRAM_PATH)) {
        File f = LittleFS.open(PROGRAM_PATH, "r");
        size_t len = f ? f.size() : 0;
        uint8_t* bytes = len > 0 && len <= VEIN_MAX_PROGRAM ? (uint8_t*)malloc(len) : nullptr;
        if (bytes && f.read(bytes, len) == len) {
            uploaded = bytes;
            program = bytes;
            program_len = len;
            f.close();
            say("loaded the saved program");
            return;
        }
        free(bytes);
        if (f) f.close();
    }
#endif
    program = vein_default_app;
    program_len = vein_default_app_len;
    say("no saved program: running the built-in blink");
}

void setup() {
#if defined(ESP32)
    Serial.setRxBufferSize(1024);
#endif
    Serial.begin(VEIN_BAUD);
    unsigned long start = millis();
    while (!Serial && millis() - start < 1500) delay(10);  // boards with native USB
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040) || defined(ARDUINO_ARCH_SAMD)
    analogReadResolution(12);
#endif
    Serial.println();
    Serial.print("vein-runner " VEIN_RUNNER_VERSION " ready: ABI 2, programs up to ");
    Serial.print(VEIN_MAX_PROGRAM / 1024);
    Serial.print(" KB, free heap ");
    Serial.println(free_heap());
#ifdef VEIN_HAS_FS
#if defined(ESP32)
    fs_ok = LittleFS.begin(true);
#else
    fs_ok = LittleFS.begin();
#endif
    if (!fs_ok) say("no filesystem: uploads last until the next reset");
#endif
    // The uploader resets most boards when it opens the port: listen before anything else.
    start = millis();
    while (millis() - start < 1500 && !vb_poll()) delay(5);
    if (vein_pending_kind()) handle_pending();
    wifi_start_saved();
    if (program == nullptr) load_program();
}

void loop() {
    if (vein_pending_kind()) {
        handle_pending();
        return;
    }
    if (finished || program == nullptr) {
        vb_poll();
        delay(10);
        return;
    }
    char line[96];
    vein_memory_reset();
    unsigned long largest = vein_largest_block();
    if (largest) {
        snprintf(line, sizeof line, "starting the program: %lu KB free, largest block %lu KB",
                 (unsigned long)(vein_free_memory() / 1024), largest / 1024);
    } else {
        snprintf(line, sizeof line, "starting the program: %lu KB free", (unsigned long)(vein_free_memory() / 1024));
    }
    say(line);
    vein_run_result r;
    vein_host_run(program, program_len, &r);
    say(r.message);
    if (vein_memory_lowest()) {
        snprintf(line, sizeof line, "lowest free memory while it ran: %lu KB", (unsigned long)(vein_memory_lowest() / 1024));
        say(line);
    }
#if defined(ESP32)
    // The most C stack any program has used since the board started, against what it has.
    // wasm3 cannot tail-call on Xtensa (ESP32, ESP32-S3), so programs there need much more.
    snprintf(line, sizeof line, "C stack: at most %lu KB used of %lu KB",
             (unsigned long)((VEIN_LOOP_STACK - uxTaskGetStackHighWaterMark(NULL)) / 1024),
             (unsigned long)(VEIN_LOOP_STACK / 1024));
    say(line);
#endif
    if (r.status != VEIN_RUN_STOPPED) {
        finished = true;
        say("waiting for a new program (or press reset to run this one again)");
    }
}
