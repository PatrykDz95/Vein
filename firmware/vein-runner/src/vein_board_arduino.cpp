// vein_board.h on the Arduino API. Tuned for ESP32 (Arduino core 3.x) and the Raspberry Pi
// Pico (arduino-pico); other Arduino boards with enough RAM fall back to plain Arduino calls.
#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>

extern "C" {
#include "vein_board.h"
#include "vein_proto.h"
}

#if defined(ESP32)
#include <esp_timer.h>
#endif

#if defined(ESP32) && defined(SOC_GPIO_PIN_COUNT)
#define VEIN_PIN_COUNT SOC_GPIO_PIN_COUNT
#elif defined(NUM_DIGITAL_PINS)
#define VEIN_PIN_COUNT NUM_DIGITAL_PINS
#else
#define VEIN_PIN_COUNT 64
#endif

static bool wire_started = false;
static bool spi_started = false;
static vp_magic upload_magic;
static volatile bool upload_waiting = false;

static bool valid_pin(uint32_t pin) {
#if defined(LED_BUILTIN)
    if (pin == (uint32_t)LED_BUILTIN) return true;  // a virtual pin on some boards (Pico W)
#endif
    return pin < (uint32_t)VEIN_PIN_COUNT;
}

extern "C" int32_t vb_pin_mode(uint32_t pin, uint32_t mode) {
    if (!valid_pin(pin)) return -1;
    switch (mode) {
        case 1: pinMode(pin, OUTPUT); break;
        case 2: pinMode(pin, INPUT_PULLUP); break;
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040)
        case 3: pinMode(pin, INPUT_PULLDOWN); break;
#endif
        default: pinMode(pin, INPUT); break;
    }
    return 0;
}

extern "C" int32_t vb_digital_write(uint32_t pin, uint32_t high) {
    if (!valid_pin(pin)) return -1;
    digitalWrite(pin, high ? HIGH : LOW);
    return 0;
}

extern "C" int32_t vb_digital_read(uint32_t pin) {
    if (!valid_pin(pin)) return -1;
    return digitalRead(pin) == HIGH ? 1 : 0;
}

extern "C" int32_t vb_pwm(uint32_t pin, uint32_t freq_hz, uint32_t duty) {
    if (!valid_pin(pin)) return -1;
    if (freq_hz == 0) {
#if defined(ESP32)
        ledcDetach(pin);
#else
        analogWrite(pin, 0);
#endif
        pinMode(pin, OUTPUT);
        digitalWrite(pin, LOW);
        return 0;
    }
#if defined(ESP32)
    // LEDC: frequency x 2^bits must stay within its 80 MHz clock.
    uint8_t bits = 14;
    while (bits > 1 && ((uint64_t)freq_hz << bits) > 80000000ull) bits--;
    analogWriteResolution(pin, bits);
    analogWriteFrequency(pin, freq_hz);
    analogWrite(pin, (int)(((uint64_t)duty * ((1u << bits) - 1)) / 65535u));
#elif defined(ARDUINO_ARCH_RP2040)
    // One frequency for every PWM pin on the Pico.
    analogWriteFreq(freq_hz);
    analogWriteRange(65535);
    analogWrite(pin, (int)duty);
#else
    // Other boards: the core's fixed PWM frequency, 8 bits.
    analogWrite(pin, (int)(duty >> 8));
#endif
    return 0;
}

extern "C" int32_t vb_i2c(uint32_t addr, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
    if (!wire_started) {
        Wire.begin();
        wire_started = true;
    }
    if (rx_len > 255) return 4;
    if (tx_len > 0 || rx_len == 0) {
        Wire.beginTransmission((uint8_t)addr);
        if (tx_len > 0) Wire.write(tx, tx_len);
        uint8_t status = Wire.endTransmission(rx_len == 0);
        if (status != 0) return status;
    }
    if (rx_len > 0) {
        size_t got = Wire.requestFrom((uint8_t)addr, (uint8_t)rx_len);
        if (got < rx_len) return 2;
        for (uint32_t i = 0; i < rx_len; i++) rx[i] = (uint8_t)Wire.read();
    }
    return 0;
}

extern "C" int32_t vb_spi(uint32_t cs, uint32_t speed_hz, uint32_t mode, const uint8_t* tx, uint8_t* rx, uint32_t len) {
    if (!valid_pin(cs) || mode > 3) return 22;
    if (!spi_started) {
        SPI.begin();
        spi_started = true;
    }
    static const uint8_t modes[4] = {SPI_MODE0, SPI_MODE1, SPI_MODE2, SPI_MODE3};
    pinMode(cs, OUTPUT);
    SPI.beginTransaction(SPISettings(speed_hz, MSBFIRST, modes[mode]));
    digitalWrite(cs, LOW);
    for (uint32_t i = 0; i < len; i++) rx[i] = SPI.transfer(tx[i]);
    digitalWrite(cs, HIGH);
    SPI.endTransaction();
    return 0;
}

extern "C" int32_t vb_analog_read(uint32_t pin) {
    if (!valid_pin(pin)) return -1;
    return analogRead(pin);
}

extern "C" uint32_t vb_analog_bits(void) {
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040) || defined(ARDUINO_ARCH_SAMD)
    return 12;  // vein-runner.ino sets 12-bit reads on these
#else
    return 10;
#endif
}

extern "C" uint64_t vb_micros(void) {
#if defined(ESP32)
    return (uint64_t)esp_timer_get_time();
#elif defined(ARDUINO_ARCH_RP2040)
    return time_us_64();
#else
    static uint32_t last = 0;
    static uint64_t high = 0;
    uint32_t now = micros();
    if (now < last) high += 1ull << 32;
    last = now;
    return high | now;
#endif
}

extern "C" void vb_sleep_us(uint64_t us) {
    if (us >= 1000) delay((unsigned long)(us / 1000));  // delay() lets other tasks run
    if (us % 1000) delayMicroseconds((unsigned int)(us % 1000));
}

extern "C" void vb_log(const char* text, uint32_t len) {
    Serial.write((const uint8_t*)text, len);
    Serial.write('\n');
}

extern "C" int32_t vb_led_pin(void) {
#if defined(LED_BUILTIN)
    return (int32_t)LED_BUILTIN;
#else
    return -1;
#endif
}

extern "C" int vb_poll(void) {
    while (!upload_waiting && Serial.available() > 0) {
        if (vp_magic_feed(&upload_magic, (uint8_t)Serial.read())) upload_waiting = true;
    }
    return upload_waiting ? 1 : 0;
}

// For vein-runner.ino: whether "VEIN" arrived, and clearing it once handled.
bool vein_upload_waiting() { return upload_waiting; }
void vein_upload_clear() {
    upload_waiting = false;
    upload_magic.matched = 0;
}
