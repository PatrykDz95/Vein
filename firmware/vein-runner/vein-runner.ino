// vein-runner: runs Blood programs, built to WebAssembly with tools/build-mcu.sh, on an ESP32,
// a Raspberry Pi Pico or another Arduino board with enough RAM. Flash it once; after that,
// send new programs over USB, or over Wi-Fi on an ESP32 or Pico W, without reflashing.
// Wi-Fi: `tools/mcu wifi PORT SSID PASSWORD` once over USB; the board remembers it.
//
// Arduino IDE: open this folder, pick your board and port, Upload. Serial Monitor at 115200.
// On an ESP32, Tools > Partition Scheme: "Huge APP (3MB No OTA/1MB SPIFFS)" (the default is too
// small), and on a board with PSRAM, Tools > PSRAM: enabled. On a Pico, choose a Flash Size with
// room for a filesystem so uploads survive a reset.

#include <Arduino.h>
#include <stdio.h>

extern "C" {
#include "src/vein_abi.h"
#include "src/vein_board.h"
#include "src/vein_host.h"
#include "src/vein_proto.h"
}
#include "src/default_app.h"
#include "src/vein_board_arduino.h"
#include "src/vein_run.h"
#include "src/vein_store.h"

#if VEIN_HAS_WIFI
#include <WiFi.h>
#endif

#if defined(ESP32)
#if !defined(ESP_ARDUINO_VERSION) || ESP_ARDUINO_VERSION < ESP_ARDUINO_VERSION_VAL(3, 2, 1)
// Before 3.2.1 PWM channels shared timers whatever their frequencies, a servo and an LED too.
#error "vein-runner needs the ESP32 Arduino core 3.2.1 or newer (Tools > Board > Boards Manager)"
#endif
// Programs run on a stack of their own (src/vein_run.h); the loop task only takes uploads.
// Connecting and an upload take 3 KB of it.
SET_LOOP_TASK_STACK_SIZE(8 * 1024);
#define VEIN_MAX_PROGRAM (192u * 1024u)
#include <esp_heap_caps.h>
#include <esp_system.h>
// Set while a program runs; kept through a crash's reset, so the next start can tell.
RTC_NOINIT_ATTR static uint32_t vein_running;
#define VEIN_RUNNING 0x5EED0001u
#elif defined(ARDUINO_ARCH_RP2040)
#define VEIN_MAX_PROGRAM (128u * 1024u)
#else
#define VEIN_MAX_PROGRAM (48u * 1024u)
#endif

#define VEIN_RUNNER_VERSION "0.3.0"
#define VEIN_BAUD 115200

static const uint8_t* program = nullptr;  // the built-in blink, or what vein_store gave us
static uint32_t program_len = 0;
static uint8_t* receiving = nullptr;
static bool finished = false;

static void say(const char* a, const char* b = "") {
    char line[176];
    int n = snprintf(line, sizeof line, "vein: %s%s", a, b);
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    if (n > 0) vb_log(line, (uint32_t)n);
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
#if !defined(ESP32)
    // An ESP32 sends by itself, and its USB port's flush throws away what a computer that has only
    // just opened it has not read yet.
    s->flush();
#endif
}

static uint8_t* upload_alloc(void*, uint32_t size) {
    free(receiving);
#if defined(ESP32)
    // Internal RAM, though malloc would put it in PSRAM where there is some: flash is written from
    // PSRAM a few bytes at a time. What does not fit there goes to flash as it arrives (upload_begin).
    receiving = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (receiving == nullptr && !vein_store_works()) receiving = (uint8_t*)malloc(size);
#else
    receiving = (uint8_t*)malloc(size);
#endif
    return receiving;
}

// A program bigger than the free RAM in one piece (107 KB at best on an ESP32 without PSRAM) goes
// straight to flash, over the saved one.
static int upload_begin(void*, uint32_t size) {
    program = nullptr;
    return vein_store_direct_begin(size) ? 0 : -1;
}

static int upload_keep(void*, uint32_t at, const uint8_t* bytes, uint32_t len) {
    return vein_store_direct_put(at, bytes, len) ? 0 : -1;
}

static void load_program();

static void receive_upload(Stream* from) {
    vp_io io = {from, stream_read, stream_write, upload_alloc, upload_begin, upload_keep};
    uint8_t* bytes = nullptr;
    uint32_t len = 0;
    const char* err = nullptr;
    if (vp_receive(&io, VEIN_MAX_PROGRAM, &bytes, &len, &err) != 0) {
        free(receiving);
        receiving = nullptr;
        say("upload failed: ", err);
        if (program == nullptr) {  // the saved one was already being overwritten
            load_program();
            finished = false;
        }
        return;
    }
    receiving = nullptr;
    finished = false;
    if (bytes == nullptr) {
        program = vein_store_direct_end(len);
        program_len = len;
        if (program == nullptr) {
            say("the program did not read back from flash as it was sent; upload it again");
            load_program();
        }
        return;
    }
    bool saved = false;
    program = vein_store_adopt(bytes, len, &saved);
    program_len = len;
    if (!saved) say("could not save the program; it runs until the next reset");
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
    char line[112];
    String ip = WiFi.localIP().toString();
    // vein-xxxxxx after the end of the board's MAC address, as `tools/mcu scan` shows it.
    uint8_t mac[6] = {0, 0, 0, 0, 0, 0};
    WiFi.macAddress(mac);
    char name[24];
    snprintf(name, sizeof name, "vein-%02x%02x%02x", mac[3], mac[4], mac[5]);
    vein_net_started(name);
    snprintf(line, sizeof line, "%s (%s.local), uploads on port %d", ip.c_str(), name, VEIN_UPLOAD_PORT);
    say("wifi: connected, ", line);
#else
    (void)ssid;
    (void)pass;
    say("this board has no Wi-Fi");
#endif
}

static void wifi_start_saved() {
#if VEIN_HAS_WIFI
    char ssid[64], pass[96];
    if (vein_store_wifi(ssid, sizeof ssid, pass, sizeof pass)) wifi_connect(ssid, pass);
#endif
}

static void receive_wifi(Stream* from) {
    vp_io io = {from, stream_read, stream_write, upload_alloc, nullptr, nullptr};
    char ssid[64], pass[96];
    const char* err = nullptr;
    if (vp_receive_wifi(&io, ssid, sizeof ssid, pass, sizeof pass, &err) != 0) {
        say("wifi settings failed: ", err);
        return;
    }
    if (!vein_store_save_wifi(ssid, pass)) say("could not save the Wi-Fi settings; they last until the next reset");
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
    uint32_t len = 0;
    const uint8_t* saved = vein_store_program(&len);
    if (saved != nullptr) {
        program = saved;
        program_len = len;
        say("loaded the saved program");
        return;
    }
    program = vein_default_app;
    program_len = vein_default_app_len;
    say("no saved program: running the built-in blink");
}

// After a crash (a stack overflow, say), the program is not started again by itself, or the
// board would crash and restart forever. Reset, or an upload, runs it again.
static bool crashed_last_time() {
#if defined(ESP32)
    esp_reset_reason_t why = esp_reset_reason();
    bool crashed = vein_running == VEIN_RUNNING &&
                   (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT);
    vein_running = 0;
    return crashed;
#else
    return false;
#endif
}

void setup() {
    vein_console_begin(VEIN_BAUD);
    unsigned long start = millis();
    while (!Serial && millis() - start < 1500) delay(10);  // boards with native USB
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040) || defined(ARDUINO_ARCH_SAMD)
    analogReadResolution(12);
#endif
    char hello[112];
    vb_log("", 0);
    int n = snprintf(hello, sizeof hello, "vein-runner " VEIN_RUNNER_VERSION " ready: ABI 2, programs up to %lu KB, free heap %lu",
                     (unsigned long)(VEIN_MAX_PROGRAM / 1024), (unsigned long)vein_free_memory());
    if (n > 0) vb_log(hello, (uint32_t)n);
    if (!vein_store_begin(VEIN_MAX_PROGRAM)) say("nowhere to save programs: uploads last until the next reset");
    bool crashed = crashed_last_time();
    // The uploader resets most boards when it opens the port: listen before anything else. Not
    // after waking from deep sleep, which a battery-powered board does often: uploads still
    // reach it while its program runs.
    start = millis();
    while (vb_wake_reason() == 0 && millis() - start < 1500 && !vb_poll()) delay(5);
    if (vein_pending_kind()) handle_pending();
    wifi_start_saved();
    if (program == nullptr) {
        load_program();
        if (crashed) {
            say("the program crashed the board last time, so it does not start by itself now;");
            say("press reset to run it again, or upload another");
            finished = true;
        }
    }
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
    char line[112];
    vein_memory_reset();
    int n = snprintf(line, sizeof line, "starting the program: %lu KB free", (unsigned long)(vein_free_memory() / 1024));
    if (vein_largest_block()) {
        n += snprintf(line + n, sizeof line - n, ", largest block %lu KB", (unsigned long)(vein_largest_block() / 1024));
    }
#if defined(ESP32)
    if (psramFound()) snprintf(line + n, sizeof line - n, ", PSRAM %lu KB free", (unsigned long)(ESP.getFreePsram() / 1024));
#endif
    say(line);
    vein_run_result r;
    vein_stack_report stack;
#if defined(ESP32)
    vein_running = VEIN_RUNNING;
#endif
    vein_run(program, program_len, &r, &stack);
#if defined(ESP32)
    vein_running = 0;
#endif
    vein_net_reset();  // connections a program left open would use up the pool
    vein_encoders_reset();
    vein_peripherals_reset();
    say(r.message);
    if (vein_memory_lowest()) {
        snprintf(line, sizeof line, "lowest free memory while it ran: %lu KB", (unsigned long)(vein_memory_lowest() / 1024));
        say(line);
    }
    if (stack.size) {
        snprintf(line, sizeof line, "C stack: %lu KB used of %lu KB", (unsigned long)((stack.used + 1023) / 1024),
                 (unsigned long)(stack.size / 1024));
        say(line);
    }
    if (stack.memory_limit) {
        snprintf(line, sizeof line, "RAM is short here: the program had %lu KB of memory instead of 64",
                 (unsigned long)(stack.memory_limit / 1024));
        say(line);
    }
    if (r.status == VEIN_RUN_TRAP && strstr(r.message, "C stack")) {
        say("calls nest too deep for this stack: deep recursion, or a board with more RAM (docs/microcontrollers.md)");
    }
    if (r.status != VEIN_RUN_STOPPED) {
        finished = true;
        say("waiting for a new program (or press reset to run this one again)");
    }
}
