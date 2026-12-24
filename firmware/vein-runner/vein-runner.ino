// vein-runner: runs Blood programs, built to WebAssembly with tools/build-mcu.sh, on an ESP32,
// a Raspberry Pi Pico or another Arduino board with enough RAM. Flash it once; after that,
// send new programs over USB with tools/upload, without reflashing.
//
// Arduino IDE: open this folder, pick your board and port, Upload. Serial Monitor at 115200.
// On a Pico, choose a Flash Size with room for a filesystem so uploads survive a reset.

#include <Arduino.h>

#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040)
#include <LittleFS.h>
#define VEIN_HAS_FS 1
#endif

extern "C" {
#include "src/vein_board.h"
#include "src/vein_host.h"
#include "src/vein_proto.h"
}
#include "src/default_app.h"

bool vein_upload_waiting();
void vein_upload_clear();

#if defined(ESP32)
#if !defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3
#error "vein-runner needs the ESP32 Arduino core 3.0 or newer (Tools > Board > Boards Manager)"
#endif
// wasm3 and the program run on the loop task; a BME280 and display program needs ~22 KB.
SET_LOOP_TASK_STACK_SIZE(48 * 1024);
#define VEIN_MAX_PROGRAM (192u * 1024u)
#elif defined(ARDUINO_ARCH_RP2040)
#define VEIN_MAX_PROGRAM (128u * 1024u)
#else
#define VEIN_MAX_PROGRAM (48u * 1024u)
#endif

#define VEIN_RUNNER_VERSION "0.1.0"
#define VEIN_BAUD 115200
static const char PROGRAM_PATH[] = "/vein.wasm";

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

// --- serial upload (src/vein_proto.h) ---

static int serial_read(void*, uint32_t timeout_ms) {
    unsigned long start = millis();
    while (Serial.available() <= 0) {
        if (millis() - start >= timeout_ms) return -1;
        delay(1);
    }
    return Serial.read();
}

static void serial_write(void*, const uint8_t* bytes, size_t len) {
    Serial.write(bytes, len);
    Serial.flush();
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

static void receive_upload() {
    vein_upload_clear();
    vp_io io = {nullptr, serial_read, serial_write, upload_alloc};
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
    Serial.print("vein-runner " VEIN_RUNNER_VERSION " ready: ABI 1, programs up to ");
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
    // The uploader resets most boards when it opens the port: listen before running anything.
    start = millis();
    while (millis() - start < 1500 && !vb_poll()) delay(5);
    if (!vein_upload_waiting()) load_program();
}

void loop() {
    if (vein_upload_waiting()) {
        receive_upload();
        return;
    }
    if (finished || program == nullptr) {
        vb_poll();
        delay(10);
        return;
    }
    vein_run_result r;
    vein_host_run(program, program_len, &r);
    say(r.message);
    if (r.status != VEIN_RUN_STOPPED) {
        finished = true;
        say("waiting for a new program (or press reset to run this one again)");
    }
}
