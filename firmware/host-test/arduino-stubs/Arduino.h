// Declarations of the Arduino API calls vein-runner uses, as the ESP32 core 3.x and arduino-pico
// document them. Only for compile-checking the firmware in CI; nothing here runs.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HIGH 1
#define LOW 0
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define INPUT_PULLDOWN 0x09
#define OUTPUT_OPEN_DRAIN 0x13
#define LED_BUILTIN 2
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
int digitalRead(uint8_t pin);
int analogRead(uint8_t pin);
void analogReadResolution(uint8_t bits);
void analogWrite(uint8_t pin, int value);
unsigned long pulseIn(uint8_t pin, uint8_t state, unsigned long timeout);
unsigned long millis(void);
unsigned long micros(void);
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
void noInterrupts(void);
void interrupts(void);
class String {
  public:
    String(const char* s = "");
    const char* c_str() const;
    unsigned int length() const;
    bool operator==(const String& other) const;
};
class Stream {
  public:
    virtual int available() = 0;
    virtual int read() = 0;
    virtual size_t write(uint8_t b) = 0;
    virtual size_t write(const uint8_t* buf, size_t len) = 0;
    virtual void flush() = 0;
};
#if defined(ESP32)
#define ESP_ARDUINO_VERSION_MAJOR 4
#define ESP_ARDUINO_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))
#define ESP_ARDUINO_VERSION ESP_ARDUINO_VERSION_VAL(4, 0, 0)
uint32_t getXtalFrequencyMhz();
void rgbLedWrite(uint8_t pin, uint8_t red, uint8_t green, uint8_t blue);
#define SOC_GPIO_PIN_COUNT 40
#define SET_LOOP_TASK_STACK_SIZE(sz) size_t getArduinoLoopTaskStackSize(void) { return sz; }
bool ledcAttach(uint8_t pin, uint32_t freq, uint8_t resolution);
bool ledcWrite(uint8_t pin, uint32_t duty);
bool ledcDetach(uint8_t pin);
// FreeRTOS as ESP-IDF has it: stack sizes in bytes.
typedef void* TaskHandle_t;
typedef uint8_t StackType_t;
typedef unsigned int UBaseType_t;
typedef int BaseType_t;
typedef uint32_t TickType_t;
typedef struct { uint8_t opaque[400]; } StaticTask_t;
typedef void (*TaskFunction_t)(void*);
#define pdTRUE 1
#define portMAX_DELAY 0xFFFFFFFFu
TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack_bytes, void* arg,
                                           UBaseType_t priority, StackType_t* stack, StaticTask_t* tcb, BaseType_t core);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
UBaseType_t uxTaskPriorityGet(TaskHandle_t task);
BaseType_t xPortGetCoreID(void);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
void xTaskNotifyGive(TaskHandle_t task);
void vTaskSuspend(TaskHandle_t task);
void vTaskDelete(TaskHandle_t task);
#define RTC_NOINIT_ATTR
bool psramFound(void);
struct EspClass { uint32_t getFreeHeap(); uint32_t getMaxAllocHeap(); uint32_t getFreePsram(); uint64_t getEfuseMac(); };
void configTime(long gmtOffset_sec, int daylightOffset_sec, const char* server1, const char* server2 = nullptr,
                const char* server3 = nullptr);
extern EspClass ESP;
typedef struct { int owner; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED {0}
void portENTER_CRITICAL(portMUX_TYPE* mux);
void portEXIT_CRITICAL(portMUX_TYPE* mux);
typedef union {
    struct {
        uint32_t duration0 : 15;
        uint32_t level0 : 1;
        uint32_t duration1 : 15;
        uint32_t level1 : 1;
    };
    uint32_t val;
} rmt_data_t;
typedef enum { RMT_RX_MODE, RMT_TX_MODE } rmt_ch_dir_t;
typedef enum { RMT_MEM_NUM_BLOCKS_1 = 1 } rmt_reserve_memsize_t;
#define RMT_WAIT_FOR_EVER 0xFFFFFFFF
bool rmtDeinit(int pin);
bool rmtInit(int pin, rmt_ch_dir_t channel_direction, rmt_reserve_memsize_t memsize, uint32_t frequency_Hz);
bool rmtWrite(int pin, rmt_data_t* data, size_t num_rmt_symbols, uint32_t timeout_ms);
#endif
#if defined(ARDUINO_ARCH_RP2040)
#define NUM_DIGITAL_PINS 30
void analogWriteFreq(uint32_t freq);
void analogWriteRange(uint32_t range);
uint64_t time_us_64(void);
void busy_wait_us_32(uint32_t us);
struct RP2040Class { int getFreeHeap(); void reboot(); void idleOtherCore(); void resumeOtherCore(); };
extern RP2040Class rp2040;
#endif
class HardwareSerial : public Stream {
  public:
    void begin(unsigned long baud);
    void setRxBufferSize(size_t size);
    int available() override;
    int read() override;
    size_t write(uint8_t b) override;
    size_t write(const uint8_t* buf, size_t len) override;
    void flush() override;
    size_t print(const char* s);
    size_t print(unsigned long n);
    size_t println(const char* s = "");
    size_t println(unsigned long n);
    operator bool();
};
extern HardwareSerial Serial;
