// Declarations of the Arduino API calls vein-runner uses, as the ESP32 core 3.x and arduino-pico
// document them. Only for compile-checking the firmware in CI; nothing here runs.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#define HIGH 1
#define LOW 0
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define INPUT_PULLDOWN 0x09
#define LED_BUILTIN 2
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
int digitalRead(uint8_t pin);
int analogRead(uint8_t pin);
void analogReadResolution(uint8_t bits);
void analogWrite(uint8_t pin, int value);
unsigned long millis(void);
unsigned long micros(void);
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
#if defined(ESP32)
#define ESP_ARDUINO_VERSION_MAJOR 3
#define SOC_GPIO_PIN_COUNT 40
#define SET_LOOP_TASK_STACK_SIZE(sz) size_t getArduinoLoopTaskStackSize(void) { return sz; }
void analogWriteResolution(uint8_t pin, uint8_t bits);
void analogWriteFrequency(uint8_t pin, uint32_t freq);
bool ledcDetach(uint8_t pin);
struct EspClass { uint32_t getFreeHeap(); };
extern EspClass ESP;
#endif
#if defined(ARDUINO_ARCH_RP2040)
#define NUM_DIGITAL_PINS 30
void analogWriteFreq(uint32_t freq);
void analogWriteRange(uint32_t range);
uint64_t time_us_64(void);
struct RP2040Class { int getFreeHeap(); };
extern RP2040Class rp2040;
#endif
class HardwareSerial {
  public:
    void begin(unsigned long baud);
    void setRxBufferSize(size_t size);
    int available();
    int read();
    size_t write(uint8_t b);
    size_t write(const uint8_t* buf, size_t len);
    void flush();
    size_t print(const char* s);
    size_t print(unsigned long n);
    size_t println(const char* s = "");
    size_t println(unsigned long n);
    operator bool();
};
extern HardwareSerial Serial;
