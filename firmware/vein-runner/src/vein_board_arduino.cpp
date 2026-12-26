// vein_board.h on the Arduino API. Tuned for ESP32 (Arduino core 3.x) and the Raspberry Pi
// Pico (arduino-pico); other Arduino boards with enough RAM fall back to plain Arduino calls.
// Wi-Fi (TCP for programs, uploads over the network) on the ESP32 and the Pico W.
#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>

extern "C" {
#include <stdio.h>

#include "vein_abi.h"
#include "vein_board.h"
#include "vein_host.h"
#include "vein_improv.h"
#include "vein_proto.h"
}
#include "vein_board_arduino.h"

#if defined(ESP32)
#include <esp_heap_caps.h>
#include <esp_timer.h>
static portMUX_TYPE vein_mux = portMUX_INITIALIZER_UNLOCKED;
#define VEIN_CRITICAL_BEGIN() portENTER_CRITICAL(&vein_mux)
#define VEIN_CRITICAL_END() portEXIT_CRITICAL(&vein_mux)
#else
#define VEIN_CRITICAL_BEGIN() noInterrupts()
#define VEIN_CRITICAL_END() interrupts()
#endif

#if VEIN_HAS_WIFI
#include <WiFi.h>
#if defined(ESP32)
#include <ESPmDNS.h>
#include <esp_mac.h>
#else
#include <LEAmDNS.h>
#endif
#endif

#if defined(ESP32) && defined(SOC_GPIO_PIN_COUNT)
#define VEIN_PIN_COUNT SOC_GPIO_PIN_COUNT
#elif defined(NUM_DIGITAL_PINS)
#define VEIN_PIN_COUNT NUM_DIGITAL_PINS
#else
#define VEIN_PIN_COUNT 64
#endif

// ESP32-C3, C6 and S3 boards come with a USB-serial chip on UART0, with the chip's own USB port, or
// with both, and Arduino's Serial is only one of them (UART0 unless "USB CDC On Boot" is on). One
// firmware file has to talk to all of them, so the runner uses the other port as well.
#if defined(ESP32)
#include <soc/soc_caps.h>
#endif
#if defined(ESP32) && defined(SOC_USB_SERIAL_JTAG_SUPPORTED) && SOC_USB_SERIAL_JTAG_SUPPORTED && !ARDUINO_USB_CDC_ON_BOOT
#define VEIN_USB_PORT 1
#include <HWCDC.h>
static HWCDC usb_port;
static vp_magic usb_magic;
#else
#define VEIN_USB_PORT 0
#endif

static bool wire_started = false;
static bool spi_started = false;
static vp_magic serial_magic;
static int pending_kind = 0;           // VP_UPLOAD, VP_WIFI or VP_IMPROV once it arrived
static Stream* pending_stream = nullptr;

#if VEIN_HAS_WIFI
static WiFiServer upload_server(VEIN_UPLOAD_PORT);
static WiFiClient console;             // a connected uploader: takes uploads, gets the log
static vp_magic net_magic;
static bool server_started = false;
static bool net_wanted;  // Wi-Fi was told to connect, and vein_net_check has not seen it up yet
static unsigned long net_checked_at;
#endif

static bool valid_pin(uint32_t pin) {
#if defined(LED_BUILTIN)
    if (pin == (uint32_t)LED_BUILTIN) return true;  // a virtual pin on some boards (Pico W)
#endif
    return pin < (uint32_t)VEIN_PIN_COUNT;
}

// The frequency each pin's PWM runs at, 0 for none.
static uint32_t pwm_hz[VEIN_PIN_COUNT];

extern "C" int32_t vb_pin_mode(uint32_t pin, uint32_t mode) {
    if (!valid_pin(pin)) return -1;
    if (pin < VEIN_PIN_COUNT) pwm_hz[pin] = 0;  // pinMode ends its PWM: nothing to stop later
    switch (mode) {
        case 1: pinMode(pin, OUTPUT); break;
        case 2: pinMode(pin, INPUT_PULLUP); break;
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040)
        case 3: pinMode(pin, INPUT_PULLDOWN); break;
#else
        case 3: return VEIN_UNSUPPORTED;  // no pull-down on this board: vein.Error.Unsupported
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


#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/clocks.h>
#include <hardware/gpio.h>
#include <hardware/pwm.h>

static uint32_t pwm_freq[NUM_PWM_SLICES];     // what each slice runs at, 0 before its first use
static uint16_t pwm_duty[NUM_PWM_SLICES][2];  // and its two channels' duties

static uint32_t pwm_level(uint32_t duty, uint32_t counts) {
    return (uint32_t)(((uint64_t)duty * counts + 32767u) / 65535u);  // `counts` is always high
}

// The slices directly, not analogWrite: arduino-pico raises any frequency under 100 Hz to 100, so
// a servo's 50 Hz came out twice as fast with pulses half as long, and it keeps one frequency for
// all pins, restarting them all when it changes.
static int32_t pwm_start(uint32_t pin, uint32_t freq_hz, uint32_t duty) {
    if (pin >= NUM_BANK0_GPIOS) return VEIN_UNSUPPORTED;  // the Pico W's LED is on the radio chip
    // The period in sixteenths of a clock, the divider's unit, over a counter of at most 65535.
    uint64_t period16 = (uint64_t)clock_get_hz(clk_sys) * 16u / freq_hz;
    uint32_t div16 = (uint32_t)((period16 + 65534u) / 65535u);
    if (div16 < 16) div16 = 16;
    if (div16 > 0xFFF) return VEIN_UNSUPPORTED;  // under 12 Hz at 200 MHz
    uint32_t counts = (uint32_t)(period16 / div16);
    if (counts < 2) return VEIN_UNSUPPORTED;
    uint slice = pwm_gpio_to_slice_num(pin), channel = pwm_gpio_to_channel(pin);
    pwm_duty[slice][channel] = (uint16_t)(duty > 65535u ? 65535u : duty);
    if (pwm_freq[slice] != freq_hz) {
        pwm_set_clkdiv_int_frac(slice, (uint8_t)(div16 >> 4), (uint8_t)(div16 & 15));
        pwm_set_wrap(slice, (uint16_t)(counts - 1));
        // The slice's other pin takes the new frequency too, and keeps its duty.
        pwm_set_chan_level(slice, channel ^ 1u, (uint16_t)pwm_level(pwm_duty[slice][channel ^ 1u], counts));
        pwm_freq[slice] = freq_hz;
    }
    pwm_set_chan_level(slice, channel, (uint16_t)pwm_level(pwm_duty[slice][channel], counts));
    pwm_set_enabled(slice, true);
    gpio_set_function(pin, GPIO_FUNC_PWM);
    return 0;
}
#endif

#if defined(ESP32)
// The duty resolution for a frequency, 0 if LEDC cannot make it. Its timer divides a clock by up to
// 1024 and counts to 2^bits: 40 MHz, the crystal, on the C3, C6 and S3, where the core picks that
// one, and 80 MHz on an ESP32, which can also fall back to a slower clock for low frequencies.
static uint8_t ledc_bits(uint32_t freq_hz) {
#if defined(SOC_LEDC_SUPPORT_XTAL_CLOCK) && SOC_LEDC_SUPPORT_XTAL_CLOCK
    uint64_t clock = (uint64_t)getXtalFrequencyMhz() * 1000000u;
    const bool slower_clock = false;
#else
    uint64_t clock = 80000000u;
    const bool slower_clock = true;
#endif
    // One bit less than the counter has: a duty of 2^bits, fully on, does not fit at its full width.
    const uint8_t widest = SOC_LEDC_TIMER_BIT_WIDTH - 1;
    uint8_t bits = widest < 14 ? widest : 14;
    while (bits > 1 && ((uint64_t)freq_hz << bits) > clock) bits--;
    if (((uint64_t)freq_hz << bits) > clock) return 0;
    if (!slower_clock) {
        while (bits < widest && ((uint64_t)freq_hz << bits) * 1023u < clock) bits++;
        if (((uint64_t)freq_hz << bits) * 1023u < clock) return 0;
    }
    return bits;
}
#endif

extern "C" int32_t vb_pwm(uint32_t pin, uint32_t freq_hz, uint32_t duty) {
    if (!valid_pin(pin)) return -1;
    if (duty > 65535) duty = 65535;
    if (pin >= VEIN_PIN_COUNT) {  // the built-in LED of boards where it is not a plain pin
#if defined(ESP32) && defined(RGB_BUILTIN)
        uint8_t level = freq_hz == 0 ? 0 : (uint8_t)(duty / 257u);
        rgbLedWrite(pin, level, level, level);
        return 0;
#else
        return VEIN_UNSUPPORTED;
#endif
    }
    uint32_t running_hz = pwm_hz[pin];
    if (freq_hz == 0) {
        pwm_hz[pin] = 0;
#if defined(ESP32)
        if (running_hz != 0) ledcDetach(pin);
#elif !defined(ARDUINO_ARCH_RP2040)
        analogWrite(pin, 0);
#endif
        pinMode(pin, OUTPUT);
        digitalWrite(pin, LOW);
        return 0;
    }
#if defined(ESP32)
    // Not analogWriteFrequency/Resolution: they keep one frequency for all pins, so with a servo at
    // 50 Hz and an LED at 1 kHz each write put the pin on the other's frequency for a moment and
    // restarted its timer, which makes a servo twitch. A pin is attached once and then only its duty
    // changes; pins with the same frequency share a timer, others get one of their own.
    uint8_t bits = ledc_bits(freq_hz);
    if (bits == 0) return VEIN_UNSUPPORTED;
    uint32_t level = (uint32_t)((((uint64_t)duty << bits) + 32767u) / 65535u);  // 0 .. 2^bits, fully on
    if (running_hz == freq_hz && ledcWrite(pin, level)) return 0;
    // Not on yet, on at another frequency, or taken since by another use of the pin.
    if (running_hz != 0) ledcDetach(pin);
    pwm_hz[pin] = 0;
    if (!ledcAttach(pin, freq_hz, bits)) return -16;  // EBUSY: no free channel, or timer for one more frequency
    pwm_hz[pin] = freq_hz;
    if (!ledcWrite(pin, level)) return -5;
#elif defined(ARDUINO_ARCH_RP2040)
    (void)running_hz;
    int32_t r = pwm_start(pin, freq_hz, duty);
    if (r != 0) return r;
    pwm_hz[pin] = freq_hz;
#else
    // Other boards: the core's fixed PWM frequency, 8 bits.
    (void)running_hz;
    analogWrite(pin, (int)(duty >> 8));
    pwm_hz[pin] = freq_hz;
#endif
    return 0;
}

// The longest transfer each way. Wire quietly drops what its buffer cannot hold and reports success,
// so longer ones are refused here (status 1, "data too long").
#if defined(ESP32) || defined(ARDUINO_ARCH_RP2040)
#define VEIN_I2C_MAX 256u
typedef size_t vein_i2c_len;
#else
#define VEIN_I2C_MAX 255u
typedef uint8_t vein_i2c_len;
#endif

extern "C" int32_t vb_i2c(uint32_t addr, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
    if (tx_len > VEIN_I2C_MAX || rx_len > VEIN_I2C_MAX) return 1;
    if (!wire_started) {
#if defined(ESP32)
        Wire.setBufferSize(VEIN_I2C_MAX);  // 128 otherwise; arduino-pico has 256
#endif
        Wire.begin();
        wire_started = true;
    }
    if (tx_len > 0 || rx_len == 0) {
        Wire.beginTransmission((uint8_t)addr);
        if (tx_len > 0 && Wire.write(tx, tx_len) != tx_len) {
            Wire.endTransmission();
            return 1;
        }
        uint8_t status = Wire.endTransmission(rx_len == 0);
#if defined(ARDUINO_ARCH_RP2040)
        // arduino-pico gives 4 ("other error") when the device does not acknowledge, 5 for a
        // timeout; other cores say 2 or 3. Drivers tell a missing device by it.
        if (status == 4) status = 2;
#endif
        if (status != 0) return status;
    }
    if (rx_len > 0) {
        size_t got = Wire.requestFrom((uint8_t)addr, (vein_i2c_len)rx_len);
        if (got < rx_len) return 2;
        for (uint32_t i = 0; i < rx_len; i++) rx[i] = (uint8_t)Wire.read();
    }
    return 0;
}

// Makes a pin an output that is high from the start, without a low blip on the way.
static void output_high(uint32_t pin) {
#if defined(ARDUINO_ARCH_RP2040)
    // digitalWrite() would only let go of a pin that had a pull-up, and leave its level low.
    if (pin < NUM_BANK0_GPIOS) gpio_put(pin, 1);
#endif
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
}

extern "C" int32_t vb_spi(uint32_t cs, uint32_t speed_hz, uint32_t mode, const uint8_t* tx, uint8_t* rx, uint32_t len) {
    if (!valid_pin(cs) || mode > 3 || speed_hz == 0) return 22;
#if defined(ARDUINO_ARCH_RP2040)
    // Below the slowest clock the chip can make (738 Hz from 48 MHz) it would make none, and the
    // transfer would never end.
    if ((uint64_t)speed_hz * 254u * 256u <= clock_get_hz(clk_peri)) return 22;
#endif
    if (!spi_started) {
        SPI.begin();
        spi_started = true;
    }
    static const uint8_t modes[4] = {SPI_MODE0, SPI_MODE1, SPI_MODE2, SPI_MODE3};
    // High before the bus is set up: modes 2 and 3 raise the idle clock, and a device that was
    // already selected counted that as the first bit of its first transfer.
    output_high(cs);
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

void vein_console_begin(unsigned long baud) {
#if defined(ESP32)
    Serial.setRxBufferSize(1024);
#endif
    Serial.begin(baud);
#if VEIN_USB_PORT
    usb_port.setRxBufferSize(1024);
    usb_port.setTxBufferSize(1024);  // with no computer attached it keeps the latest lines
    usb_port.begin();
    usb_port.setTxTimeoutMs(10);     // a terminal that stopped reading must not hold programs up
#endif
}

extern "C" void vb_log(const char* text, uint32_t len) {
    Serial.write((const uint8_t*)text, len);
    Serial.write('\n');
#if VEIN_USB_PORT
    usb_port.write((const uint8_t*)text, len);
    usb_port.write('\n');
#endif
#if VEIN_HAS_WIFI
    if (console && console.connected()) {
        console.write((const uint8_t*)text, len);
        console.write('\n');
    }
#endif
}

extern "C" int32_t vb_led_pin(void) {
#if defined(LED_BUILTIN)
    return (int32_t)LED_BUILTIN;
#else
    return -1;
#endif
}

// ---- memory ----

static uint32_t mem_lowest = 0xFFFFFFFFu;
static uint32_t mem_checked_at;
static bool mem_warned;

// Not ESP.getFreeHeap(): on a plain ESP32 it counts the instruction RAM too, which only wasm3's
// compiled code can use.
uint32_t vein_free_memory() {
#if defined(ESP32)
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#elif defined(ARDUINO_ARCH_RP2040)
    return (uint32_t)rp2040.getFreeHeap();
#else
    return 0;
#endif
}

uint32_t vein_largest_block() {
#if defined(ESP32)
    return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return 0;
#endif
}

static void mem_sample(bool now) {
    uint32_t t = millis();
    if (!now && t - mem_checked_at < 50) return;
    mem_checked_at = t;
    uint32_t free_now = vein_free_memory();
    if (free_now == 0) return;
    if (free_now < mem_lowest) mem_lowest = free_now;
    if (free_now < 16u * 1024u && !mem_warned) {
        mem_warned = true;
        char line[64];
        int n = snprintf(line, sizeof line, "vein: memory low: %lu KB free", (unsigned long)(free_now / 1024));
        vb_log(line, (uint32_t)n);
    }
}

static void mem_sample_now() { mem_sample(true); }

void vein_memory_reset() {
    vein_host_before_free = mem_sample_now;
    mem_lowest = 0xFFFFFFFFu;
    mem_warned = false;
    mem_sample(true);
}

uint32_t vein_memory_lowest() {
    mem_sample(true);
    return mem_lowest == 0xFFFFFFFFu ? 0 : mem_lowest;
}

// ---- Wi-Fi setup from a browser (vein_improv.h) ----

#if VEIN_HAS_WIFI
static vi_reader serial_improv;
#if VEIN_USB_PORT
static vi_reader usb_improv;
#endif
static const vi_reader* pending_improv = nullptr;
static int pending_asked = 0;

int vein_improv_asked(const vi_reader** r) {
    *r = pending_improv;
    return pending_asked;
}

void vein_improv_write(void* stream, const uint8_t* bytes, size_t len) { ((Stream*)stream)->write(bytes, len); }

// vein-xxxxxx after the end of the board's MAC address, as `tools/mcu scan` shows it.
static void board_name(char* name, size_t cap) {
    uint8_t mac[6] = {0, 0, 0, 0, 0, 0};
    WiFi.macAddress(mac);
#if defined(ESP32)
    // The core knows it only once Wi-Fi is on.
    if ((mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0) esp_read_mac(mac, ESP_MAC_WIFI_STA);
#endif
    snprintf(name, cap, "vein-%02x%02x%02x", mac[3], mac[4], mac[5]);
}

static const char* chip_family() {
#if defined(CONFIG_IDF_TARGET_ESP32)
    return "ESP32";
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
    return "ESP32-S3";
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
    return "ESP32-C3";
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
    return "ESP32-C6";
#elif defined(CONFIG_IDF_TARGET)
    return CONFIG_IDF_TARGET;
#elif defined(PICO_RP2350)
    return "RP2350";
#else
    return "RP2040";
#endif
}

static void improv_answer(Stream* to, int asked, const vi_reader* r) {
    if (asked == VI_STATE) {
        bool up = server_started && WiFi.status() == WL_CONNECTED;
        vi_state(vein_improv_write, to, up ? VI_CONNECTED : VI_READY);
        if (up) vi_result(vein_improv_write, to, VI_STATE, nullptr, 0);
    } else if (asked == VI_INFO) {
        char name[24];
        board_name(name, sizeof name);
        const char* const about[] = {"vein-runner", VEIN_RUNNER_VERSION, chip_family(), name};
        vi_result(vein_improv_write, to, VI_INFO, about, 4);
    } else {
        vi_error(vein_improv_write, to, r->error);
    }
}
#endif

// A byte that came over a cable: what it completes, or 0.
#if VEIN_HAS_WIFI
static int cable_feed(Stream* from, vp_magic* magic, vi_reader* improv) {
    uint8_t byte = (uint8_t)from->read();
    uint32_t now = millis();
    if (now - improv->heard > 1000) vi_forget(improv);
    improv->heard = now;
    int asked = vi_feed(improv, byte);
    if (asked == VI_CONNECT || asked == VI_NETWORKS) {
        pending_improv = improv;
        pending_asked = asked;
        return VP_IMPROV;
    }
    if (asked) improv_answer(from, asked, improv);
    if (asked || vi_inside(improv)) {
        magic->matched = 0;  // a network may be called VEIN
        return 0;
    }
    return vp_magic_feed(magic, byte);
}
#else
#define cable_feed(from, magic, improv) vp_magic_feed(magic, (uint8_t)(from)->read())
#endif

extern "C" int vb_poll(void) {
    mem_sample(false);
    while (!pending_kind && Serial.available() > 0) {
        int kind = cable_feed(&Serial, &serial_magic, &serial_improv);
        if (kind) {
            pending_kind = kind;
            pending_stream = &Serial;
        }
    }
#if VEIN_USB_PORT
    // On the C3 and S3 the core learns that a computer opened the port only by asking for a while,
    // and until then holds back what is written: ask on every poll, so READY goes out at once.
    if (usb_port) {
    }
    while (!pending_kind && usb_port.available() > 0) {
        int kind = cable_feed(&usb_port, &usb_magic, &usb_improv);
        if (kind) {
            pending_kind = kind;
            pending_stream = &usb_port;
        }
    }
#endif
#if VEIN_HAS_WIFI && !defined(ESP32)
    if (server_started) MDNS.update();  // LEAmDNS answers queries from here
#endif
#if VEIN_HAS_WIFI
    // Wi-Fi that came up after the runner stopped waiting for it: a router that starts slower, say.
    if (net_wanted && millis() - net_checked_at >= 500) vein_net_check();
    if (!pending_kind && server_started) {
        // The newest uploader wins: a connection that died without closing (Wi-Fi dropped,
        // laptop slept) must not keep the board from taking the next one.
        WiFiClient next = upload_server.accept();
        if (next) {
            if (console) console.stop();
            console = next;
            net_magic.matched = 0;
        }
        while (!pending_kind && console && console.available() > 0) {
            int kind = vp_magic_feed(&net_magic, (uint8_t)console.read());
            if (kind == VP_UPLOAD) {
                pending_kind = kind;
                pending_stream = &console;
            }
        }
    }
#endif
    return pending_kind ? 1 : 0;
}

int vein_pending_kind() { return pending_kind; }
Stream* vein_pending_stream() { return pending_stream; }
void vein_pending_clear() {
    pending_kind = 0;
    pending_stream = nullptr;
    serial_magic.matched = 0;
#if VEIN_USB_PORT
    usb_magic.matched = 0;
#endif
}

#if VEIN_HAS_WIFI
static void clock_start();
#endif

void vein_net_watch() {
#if VEIN_HAS_WIFI
    net_wanted = true;
#endif
}

bool vein_net_check() {
#if VEIN_HAS_WIFI
    if (!net_wanted) return server_started;
    net_checked_at = millis();
    if (WiFi.status() != WL_CONNECTED) return false;
    net_wanted = false;
    char name[24];
    board_name(name, sizeof name);
    clock_start();  // for the dates in TLS certificates; lwIP's SNTP waits up to 5 s before it first asks
    if (!server_started) {
        upload_server.begin();
        // `tools/mcu scan` finds boards by this: _vein._tcp, port 4242, the ABI in a TXT record.
        if (MDNS.begin(name)) {
            MDNS.addService("vein", "tcp", VEIN_UPLOAD_PORT);
            MDNS.addServiceTxt("vein", "tcp", "abi", "2");
        }
        server_started = true;
    }
    char line[112];
    int n = snprintf(line, sizeof line, "vein: wifi: connected, %s (%s.local), uploads on port %d",
                     WiFi.localIP().toString().c_str(), name, VEIN_UPLOAD_PORT);
    if (n > 0) vb_log(line, (uint32_t)n);
    return true;
#else
    return false;
#endif
}

// ---- deep sleep ----

#if defined(ESP32)
#include <esp_sleep.h>
#elif defined(ARDUINO_ARCH_RP2040)
#include <hardware/watchdog.h>
// Set in a watchdog scratch register before the restart that stands in for deep sleep on a Pico.
#define VEIN_SLEEP_MARK 0x5EE90001u
#endif

extern "C" int32_t vb_deep_sleep(uint64_t us) {
    Serial.flush();
#if VEIN_USB_PORT
    usb_port.flush();
#endif
#if defined(ESP32)
    esp_sleep_enable_timer_wakeup(us);
    esp_deep_sleep_start();  // does not return: the board starts afresh when the timer fires
    return 0;
#elif defined(ARDUINO_ARCH_RP2040)
    // No power saving yet (dormant mode needs pico-extras): wait, then restart, so programs
    // behave the same as on an ESP32.
    uint64_t start = time_us_64();
    while (time_us_64() - start < us) delay(10);
    watchdog_hw->scratch[0] = VEIN_SLEEP_MARK;
    rp2040.reboot();
    return 0;
#else
    (void)us;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" int32_t vb_wake_reason(void) {
#if defined(ESP32)
    return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER ? 1 : 0;
#elif defined(ARDUINO_ARCH_RP2040)
    static int reason = -1;
    if (reason < 0) {
        reason = watchdog_hw->scratch[0] == VEIN_SLEEP_MARK ? 1 : 0;
        watchdog_hw->scratch[0] = 0;
    }
    return reason;
#else
    return 0;
#endif
}

// ---- microsecond devices ----

extern "C" int64_t vb_pulse_in(uint32_t pin, uint32_t level, uint32_t timeout_us) {
    if (!valid_pin(pin)) return VEIN_NONE;
    unsigned long us = pulseIn(pin, level ? HIGH : LOW, timeout_us);
    return us == 0 ? VEIN_NONE : (int64_t)us;
}

// The pin as an open-drain line (DHT and 1-Wire): low, or released to the pull-up. On the
// ESP32 the pin stays in OUTPUT_OPEN_DRAIN, so critical sections only call digitalWrite.
static void line_setup(uint8_t pin) {
#if defined(ESP32)
    pinMode(pin, OUTPUT_OPEN_DRAIN);
    digitalWrite(pin, HIGH);
#else
    pinMode(pin, INPUT_PULLUP);
#endif
}

static inline void line_low(uint8_t pin) {
#if defined(ESP32)
    digitalWrite(pin, LOW);
#else
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
#endif
}

static inline void line_release(uint8_t pin) {
#if defined(ESP32)
    digitalWrite(pin, HIGH);
#else
    pinMode(pin, INPUT_PULLUP);
#endif
}

// Waits without sleeping. arduino-pico's delayMicroseconds() sleeps until a timer interrupt, which
// never comes while VEIN_CRITICAL holds interrupts off: the board would stop for good.
static inline void wait_us(uint32_t us) {
#if defined(ARDUINO_ARCH_RP2040)
    busy_wait_us_32(us);
#else
    delayMicroseconds(us);
#endif
}

// Microseconds until the pin reads `level`, or -1 after max_us.
static int32_t until_level(uint8_t pin, int level, uint32_t max_us) {
    uint32_t start = micros();
    while (digitalRead(pin) != level) {
        if ((uint32_t)(micros() - start) > max_us) return -1;
    }
    return (int32_t)(uint32_t)(micros() - start);
}

extern "C" int32_t vb_dht(uint32_t pin, uint32_t model, uint8_t* frame) {
    if (!valid_pin(pin)) return VEIN_NONE;
    line_setup(pin);
    delay(1);
    line_low(pin);
    if (model == 11) delay(20); else delayMicroseconds(1100);
    uint8_t bytes[5] = {0, 0, 0, 0, 0};
    bool ok = true;
    VEIN_CRITICAL_BEGIN();
    line_release(pin);
    // The sensor answers within 200 us: low ~80 us, high ~80 us, then 40 bits of ~50 us low and
    // 26-70 us high.
    if (until_level(pin, LOW, 250) < 0 || until_level(pin, HIGH, 100) < 0 || until_level(pin, LOW, 100) < 0) ok = false;
    for (int i = 0; ok && i < 40; i++) {
        if (until_level(pin, HIGH, 100) < 0) { ok = false; break; }
        int32_t high = until_level(pin, LOW, 100);
        if (high < 0) { ok = false; break; }
        bytes[i / 8] = (uint8_t)((bytes[i / 8] << 1) | (high > 45 ? 1 : 0));
    }
    VEIN_CRITICAL_END();
    line_release(pin);
    if (!ok) return VEIN_NONE;
    memcpy(frame, bytes, 5);
    return 0;
}

#if defined(ESP32)
static bool rmt_ready[64];
#elif defined(ARDUINO_ARCH_RP2040)
#include <hardware/clocks.h>
#include <hardware/pio.h>

// The WS2812 program from the pico-examples (ws2812.pio, T1 = 2, T2 = 5, T3 = 3): 10 PIO cycles
// a bit, side-set drives the pin. Bytes are shifted out most significant bit first.
static const uint16_t ws2812_code[] = {
    0x6221,  // 0: out    x, 1      side 0 [2]
    0x1123,  // 1: jmp    !x, 3     side 1 [1]
    0x1400,  // 2: jmp    0         side 1 [4]
    0xa442,  // 3: nop              side 0 [4]
};
static pio_program_t ws2812_program;  // zero-initialised; filled in on first use
static PIO ws2812_pio = nullptr;
static int ws2812_sm = -1;
static uint ws2812_offset = 0;
static int ws2812_pin = -1;

// Claims a state machine and room for the program on whichever PIO has both (on a Pico W one
// already drives the wireless chip).
static bool ws2812_claim() {
    ws2812_program.instructions = ws2812_code;
    ws2812_program.length = 4;
    ws2812_program.origin = -1;
    PIO pios[] = {
        pio0, pio1,
#if NUM_PIOS > 2
        pio2,
#endif
    };
    for (PIO pio : pios) {
        if (!pio_can_add_program(pio, &ws2812_program)) continue;
        int sm = pio_claim_unused_sm(pio, false);
        if (sm < 0) continue;
        ws2812_offset = pio_add_program(pio, &ws2812_program);
        ws2812_pio = pio;
        ws2812_sm = sm;
        return true;
    }
    return false;
}

static void ws2812_start(uint32_t pin) {
    PIO pio = ws2812_pio;
    uint sm = (uint)ws2812_sm;
    pio_sm_set_enabled(pio, sm, false);
    pio_gpio_init(pio, pin);
    pio_sm_set_consecutive_pindirs(pio, sm, pin, 1, true);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, ws2812_offset + 0, ws2812_offset + 3);
    sm_config_set_sideset(&c, 1, false, false);
    sm_config_set_sideset_pins(&c, pin);
    sm_config_set_out_shift(&c, false, true, 8);  // left, autopull every byte
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) / (800000.0f * 10.0f));
    pio_sm_init(pio, sm, ws2812_offset, &c);
    pio_sm_set_enabled(pio, sm, true);
    ws2812_pin = (int)pin;
}
#endif

extern "C" int32_t vb_ws2812(uint32_t pin, const uint8_t* grb, uint32_t len) {
    if (!valid_pin(pin)) return VEIN_NONE;
#if defined(ESP32)
    if (len == 0) return 0;
    if (pin >= 64) return VEIN_UNSUPPORTED;
    // Does nothing when the pin is set up already; sets it up again if pinMode took it since.
    if (!rmtInit(pin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 10000000)) return -5;
    rmt_ready[pin] = true;
    size_t n = (size_t)len * 8;
    rmt_data_t* bits = (rmt_data_t*)malloc(n * sizeof(rmt_data_t));
    if (!bits) return -12;
    // 10 MHz ticks: a 0 is 0.4 us high, 0.8 us low; a 1 is 0.8 us high, 0.4 us low.
    size_t k = 0;
    for (uint32_t i = 0; i < len; i++) {
        for (int b = 7; b >= 0; b--, k++) {
            bool one = (grb[i] >> b) & 1;
            bits[k].level0 = 1;
            bits[k].duration0 = one ? 8 : 4;
            bits[k].level1 = 0;
            bits[k].duration1 = one ? 4 : 8;
        }
    }
    // 30 us an LED. Not RMT_WAIT_FOR_EVER: if the peripheral never finished, the board would take
    // no more uploads. Then the channel is given up first, as it still reads from `bits`.
    bool ok = rmtWrite(pin, bits, n, 100 + len / 50);
    if (!ok) {
        rmtDeinit(pin);
        rmt_ready[pin] = false;
    }
    free(bits);
    delayMicroseconds(300);  // latch: newer WS2812B need 280 us low
    return ok ? 0 : -5;
#elif defined(ARDUINO_ARCH_RP2040)
    if (len == 0) return 0;
    if (pin >= NUM_BANK0_GPIOS) return VEIN_UNSUPPORTED;  // the Pico W's LED is on the radio chip
    if (ws2812_sm < 0 && !ws2812_claim()) return -16;      // EBUSY: no free state machine
    if ((int)pin != ws2812_pin) {
        ws2812_start(pin);
    } else {
        pio_gpio_init(ws2812_pio, pin);  // another use of the pin may have taken it back
        pio_sm_set_consecutive_pindirs(ws2812_pio, (uint)ws2812_sm, pin, 1, true);
    }
    for (uint32_t i = 0; i < len; i++) pio_sm_put_blocking(ws2812_pio, (uint)ws2812_sm, (uint32_t)grb[i] << 24);
    while (!pio_sm_is_tx_fifo_empty(ws2812_pio, (uint)ws2812_sm)) {
    }
    delayMicroseconds(10 + 300);  // the last byte, then the latch
    return 0;
#else
    (void)grb;
    (void)len;
    return VEIN_UNSUPPORTED;
#endif
}

// 1-Wire timings in microseconds, from the bus's standard speed. A wait can end up to 1 us early, so
// what has a lower limit (480 for a reset, 60 for a 0) gets a little more.
extern "C" int32_t vb_ow_reset(uint32_t pin) {
    if (!valid_pin(pin)) return VEIN_NONE;
    line_setup(pin);
    if (until_level(pin, HIGH, 250) < 0) return 0;  // the bus is held low
    line_low(pin);
    wait_us(490);
    VEIN_CRITICAL_BEGIN();
    line_release(pin);
    wait_us(70);
    bool present = digitalRead(pin) == LOW;
    VEIN_CRITICAL_END();
    wait_us(410);
    return present ? 1 : 0;
}

// With `power` the line ends up driven high, for a device that takes its power from it: it needs that
// within 10 us of the bit.
static void ow_bit(uint8_t pin, bool one, bool power) {
    VEIN_CRITICAL_BEGIN();
    line_low(pin);
    wait_us(one ? 6 : 62);
    line_release(pin);
    if (!power) wait_us(one ? 64 : 10);
    VEIN_CRITICAL_END();
    if (power) {
        output_high(pin);
        wait_us(one ? 64 : 10);
    }
}

static bool ow_read_bit(uint8_t pin) {
    VEIN_CRITICAL_BEGIN();
    line_low(pin);
    wait_us(3);
    line_release(pin);
    wait_us(10);
    bool one = digitalRead(pin) == HIGH;
    VEIN_CRITICAL_END();
    wait_us(53);
    return one;
}

// `power`: a strong pull-up after the last bit, until the next reset.
extern "C" int32_t vb_ow_write(uint32_t pin, const uint8_t* bytes, uint32_t len, uint32_t power) {
    if (!valid_pin(pin)) return VEIN_NONE;
    for (uint32_t i = 0; i < len; i++) {
        for (int b = 0; b < 8; b++) ow_bit(pin, (bytes[i] >> b) & 1, power && i == len - 1 && b == 7);
    }
    return 0;
}

extern "C" int32_t vb_ow_read(uint32_t pin, uint8_t* bytes, uint32_t len) {
    if (!valid_pin(pin)) return VEIN_NONE;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t v = 0;
        for (int b = 0; b < 8; b++) {
            if (ow_read_bit(pin)) v |= (uint8_t)(1u << b);
        }
        bytes[i] = v;
    }
    return 0;
}

// ---- TCP and TLS ----

#if VEIN_HAS_WIFI
#include <WiFiClientSecure.h>
#if defined(ESP32)
#include <mbedtls/error.h>
#endif
#include <new>
#include <stdarg.h>
#include <time.h>

#define VEIN_TCP_MAX 4
static WiFiClient conns[VEIN_TCP_MAX];
static bool conn_used[VEIN_TCP_MAX];

static bool conn_ok(uint32_t c) { return c < VEIN_TCP_MAX && conn_used[c]; }

// TLS connections take the handles after the TCP ones. Each session needs about 24 KB of RAM on an
// ESP32 (mbedTLS, which takes 45 during the handshake) and 40 on a Pico W (BearSSL's buffers), so there
// are only two, made when asked for and freed on close.
#define VEIN_TLS_MAX 2
static bool clock_set() { return time(nullptr) > 1700000000; }
#if defined(ESP32)
// arduino-esp32's mbedTLS is built without date checks (CONFIG_MBEDTLS_HAVE_TIME_DATE is off in every
// lib-builder config), so an expired certificate would pass. This adds them, to every certificate of
// the chain, once the board has the time: mbedTLS calls it while it checks the chain.
static int check_dates(void*, mbedtls_x509_crt* cert, int, uint32_t* flags) {
    mem_sample(true);  // a handshake is when a program has the least memory
    time_t now = time(nullptr);
    struct tm t;
    gmtime_r(&now, &t);
    auto after = [&t](const mbedtls_x509_time& c) {  // whether it is now later than `c`
        const int a[6] = {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec};
        const int b[6] = {c.year, c.mon, c.day, c.hour, c.min, c.sec};
        for (int i = 0; i < 6; i++) {
            if (a[i] != b[i]) return a[i] > b[i];
        }
        return false;
    };
    if (after(cert->valid_to)) *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
    if (!after(cert->valid_from)) *flags |= MBEDTLS_X509_BADCERT_FUTURE;
    return 0;
}

// mbedTLS allocates 16.7 KB for outgoing records, as much as for incoming ones, though what a client
// sends in a handshake is well under 1 KB. On a board without PSRAM that is most of what a program has
// left, so give back what tls_write_most and the handshake do not need. Only with the mbedTLS this was
// tried with (firmware/emu-test/net); its buffers have fixed sizes, which mbedtls_ssl_free relies on,
// so stop() has to free this one first.
#include <mbedtls/version.h>
// Not with TLS 1.3, which the core leaves off: there a server can make the client send more.
#if MBEDTLS_VERSION_MAJOR == 4 && !defined(MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH) && \
    !defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER) && !defined(MBEDTLS_SSL_PROTO_TLS1_3)
#define VEIN_SMALL_TLS_OUT 1
#define VEIN_TLS_OUT_SIZE 3072u
static const uint32_t tls_write_most = 2048;
#else
#define VEIN_SMALL_TLS_OUT 0
static const uint32_t tls_write_most = 16384;
#endif

// The size of the last allocation that failed, for telling a handshake that ran out of RAM from one
// that found a bad certificate: mbedTLS reports the second in both cases.
static volatile uint32_t alloc_failed;
static TaskHandle_t alloc_watched;
static void on_alloc_failed(size_t size, uint32_t, const char*) {
    if (xTaskGetCurrentTaskHandle() == alloc_watched) alloc_failed = size;
}

// Has the system make what a TLS connection leaves behind, once: the locks for big numbers and for the two
// hashes, and the table of keys. Each is made when it is first wanted and kept, and in the middle of a
// program that would be in the middle of the free memory.
#if MBEDTLS_VERSION_MAJOR >= 4
#include <esp_crypto_lock.h>
#include <psa/crypto.h>
static void tls_warm_up() {
    static bool done;
    if (done) return;
    done = true;
    esp_crypto_mpi_lock_acquire();
    esp_crypto_mpi_lock_release();
    psa_crypto_init();
    uint8_t some[64] = {0};
    psa_key_attributes_t about = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&about, PSA_KEY_TYPE_AES);
    psa_set_key_algorithm(&about, PSA_ALG_ECB_NO_PADDING);
    psa_set_key_usage_flags(&about, PSA_KEY_USAGE_ENCRYPT);
    psa_key_id_t id = 0;
    if (psa_import_key(&about, some, 16, &id) == PSA_SUCCESS) psa_destroy_key(id);
    size_t n = 0;
    psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t*)"vein", 4, some, sizeof some, &n);
    psa_hash_compute(PSA_ALG_SHA_384, (const uint8_t*)"vein", 4, some, sizeof some, &n);
}
#else
static void tls_warm_up() {}
#endif

class VeinTlsClient : public WiFiClientSecure {
#if VEIN_SMALL_TLS_OUT
    bool small_out = false;

    void shrink_out() {
        mbedtls_ssl_context& ssl = sslclient->ssl_ctx;
        uint8_t* old = ssl.MBEDTLS_PRIVATE(out_buf);
        if (!old) return;
        uint8_t* now = (uint8_t*)heap_caps_realloc(old, VEIN_TLS_OUT_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!now) return;
        small_out = true;
        ssl.MBEDTLS_PRIVATE(out_buf) = now;
        if (now == old) return;
        ssl.MBEDTLS_PRIVATE(out_ctr) = now + (ssl.MBEDTLS_PRIVATE(out_ctr) - old);
        ssl.MBEDTLS_PRIVATE(out_hdr) = now + (ssl.MBEDTLS_PRIVATE(out_hdr) - old);
        ssl.MBEDTLS_PRIVATE(out_len) = now + (ssl.MBEDTLS_PRIVATE(out_len) - old);
        ssl.MBEDTLS_PRIVATE(out_iv) = now + (ssl.MBEDTLS_PRIVATE(out_iv) - old);
        ssl.MBEDTLS_PRIVATE(out_msg) = now + (ssl.MBEDTLS_PRIVATE(out_msg) - old);
    }
#endif

public:
    uint32_t wrong = 0;  // after a failed handshake, what was wrong with the certificate: mbedTLS's flags

#if VEIN_SMALL_TLS_OUT
    // WiFiClientSecure calls it too, when a connection breaks.
    void stop() override {
        if (small_out) {
            uint8_t*& out = sslclient->ssl_ctx.MBEDTLS_PRIVATE(out_buf);
            memset(out, 0, VEIN_TLS_OUT_SIZE);
            heap_caps_free(out);
            out = nullptr;
            small_out = false;
        }
        WiFiClientSecure::stop();
    }
#endif

    // Connects and does the handshake as WiFiClientSecure::connect would, in two steps, to put
    // check_dates in between. 0, or what failed: 1 for the connection, else mbedTLS's error. Frees
    // `ca`, the authority's certificate, as soon as mbedTLS has read it: the handshake wants the room.
    int open(const char* host, uint16_t port, int32_t timeout_ms, char* ca) {
        setCACert(ca);
        setPlainStart();
        bool connected = connect(host, port, timeout_ms);
        setCACert(nullptr);
        free(ca);
        if (!connected) return sslclient->last_error < -1 ? sslclient->last_error : 1;
#if VEIN_SMALL_TLS_OUT
        shrink_out();
#endif
        if (clock_set()) mbedtls_ssl_conf_verify(&sslclient->ssl_conf, check_dates, nullptr);
        int code = ssl_starttls_handshake(sslclient.get());
        // The handshake fails by itself where the certificate is wrong; this is in case it ever did not.
        if (code >= 0 && mbedtls_ssl_get_verify_result(&sslclient->ssl_ctx) != 0) code = MBEDTLS_ERR_X509_CERT_VERIFY_FAILED;
        if (code < 0) {
            wrong = mbedtls_ssl_get_verify_result(&sslclient->ssl_ctx);
            stop();
            return code;
        }
        _stillinPlainStart = false;
        return 0;
    }
};
#else
typedef BearSSL::WiFiClientSecure VeinTlsClient;
static void tls_warm_up() {}
#endif
struct VeinTls {
    VeinTlsClient* client;
#if !defined(ESP32)
    BearSSL::X509List* ca;  // setTrustAnchors keeps the pointer
#endif
};
static VeinTls tls_conns[VEIN_TLS_MAX];

static VeinTlsClient* tls_of(uint32_t c) {
    if (c < VEIN_TCP_MAX || c >= VEIN_TCP_MAX + VEIN_TLS_MAX) return nullptr;
    return tls_conns[c - VEIN_TCP_MAX].client;
}

#if defined(ESP32)
// Room for the two buffers of 16.7 KB each that mbedTLS starts a connection with. A program that makes TLS
// connections has it set aside from the start, in one piece, and gets it back for the connection: by
// then the rest of the free memory is in smaller ones. A board with PSRAM has room enough.
#define VEIN_TLS_ROOM (34u * 1024u)
// What a handshake takes in all with Let's Encrypt's chain, and a little: 44 KB (firmware/emu-test/net), or
// 52 where the outgoing buffer stays large.
#define VEIN_TLS_LEAST ((VEIN_SMALL_TLS_OUT ? 48u : 56u) * 1024u)
static void* tls_room;
static bool tls_wanted;

static void tls_hold_room() {
    for (const VeinTls& t : tls_conns) {
        if (t.client) return;  // it is in use
    }
    if (tls_wanted && !tls_room) tls_room = heap_caps_malloc(VEIN_TLS_ROOM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void tls_give_room() {
    heap_caps_free(tls_room);
    tls_room = nullptr;
}

static bool tls_room_left() {
    if (psramFound()) return true;
    if (vein_free_memory() < VEIN_TLS_LEAST) return false;
    void* in = heap_caps_malloc(VEIN_TLS_ROOM / 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    void* out = heap_caps_malloc(VEIN_TLS_ROOM / 2 - 64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool both = in && out;
    heap_caps_free(in);
    heap_caps_free(out);
    return both;
}
#else
static void tls_hold_room() {}
static void tls_give_room() {}
#endif

static void tls_free(VeinTls& t) {
    if (t.client) {
        t.client->stop();
        delete t.client;
        t.client = nullptr;
    }
#if !defined(ESP32)
    delete t.ca;
    t.ca = nullptr;
#endif
}

#if defined(ESP32)
#include <esp_netif.h>
#include <lwip/priv/tcp_priv.h>
// lwIP remembers a connection for two minutes after closing it, in a block of 256 bytes wherever there
// was room at the time: in the middle of what is free now, which leaves no piece large enough for the
// next program or a TLS buffer. A board that opens a few connections from random ports can forget them.
static void forget_closed() {
    if (WiFi.status() != WL_CONNECTED) return;
    esp_netif_tcpip_exec([](void*) -> esp_err_t {
        for (int i = 0; i < 64 && tcp_tw_pcbs; i++) tcp_abort(tcp_tw_pcbs);  // in this state it only frees it
        return ESP_OK;
    }, nullptr);
}
#else
static void forget_closed() {}
#endif

static void net_say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void net_say(const char* fmt, ...) {
    char line[240];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    if (n > 0) vb_log(line, (uint32_t)(n < (int)sizeof line ? n : (int)sizeof line - 1));
}

// The address of a host. hostByName returns 1 when it finds one and arduino-esp32's returns lwIP's
// error, which is not 0 either, when it does not.
static bool resolve(const char* name, IPAddress& ip) { return WiFi.hostByName(name, ip) == 1; }

// Certificates have dates, so checking one needs the time, and SNTP starts when Wi-Fi connects.
// BearSSL (Pico W) refuses a certificate without it; an ESP32 goes on, and says so.
#if defined(ESP32)
static unsigned long clock_asked_at;

static void clock_start() {
    clock_asked_at = millis();
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
}
#else
#include <lwip/apps/sntp.h>

// arduino-pico's NTP.begin(name, name) gives up for good if it cannot resolve the first name,
// so resolve them here and start it with an address, again on each call until it runs.
static void clock_start() {
    if (sntp_enabled()) return;
    IPAddress server;
    if (resolve("pool.ntp.org", server) || resolve("time.nist.gov", server)) NTP.begin(server);
}
#endif

// Writes all of it, at most `most` bytes at a time: a TLS write sends at most one record.
template <class C>
static int32_t client_send(C& c, const uint8_t* bytes, uint32_t len, uint32_t most = 0xFFFFFFFFu) {
    if (!c.connected()) return VEIN_CLOSED;
    while (len > 0) {
        size_t n = c.write(bytes, len < most ? len : most);
        if (n == 0) return VEIN_CLOSED;
        bytes += n;
        len -= (uint32_t)n;
    }
    return 0;
}

template <class C>
static int32_t client_recv(C& c, uint8_t* into, uint32_t cap, uint32_t timeout_ms) {
    unsigned long start = millis();
    for (;;) {
        int ready = c.available();
        if (ready > 0) {
            int n = c.read(into, (size_t)ready < cap ? (size_t)ready : cap);
            return n > 0 ? n : 0;
        }
        if (!c.connected()) return VEIN_CLOSED;
        if (millis() - start >= timeout_ms) return 0;
        delay(1);
    }
}

// Copies a host name the program passed into a C string; false if it is too long.
static bool host_name(char (&name)[254], const char* host, uint32_t host_len) {
    if (host_len >= sizeof name) return false;
    memcpy(name, host, host_len);
    name[host_len] = 0;
    return true;
}
#endif

extern "C" int32_t vb_tcp_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms) {
#if VEIN_HAS_WIFI
    if (WiFi.status() != WL_CONNECTED) return VEIN_NO_NETWORK;
    char name[254];
    if (!host_name(name, host, host_len)) return VEIN_UNKNOWN_HOST;
    IPAddress ip;
    if (!resolve(name, ip)) return VEIN_UNKNOWN_HOST;
    for (uint32_t i = 0; i < VEIN_TCP_MAX; i++) {
        if (conn_used[i]) continue;
#if defined(ESP32)
        // NetworkClient's connect has its own timeout; setTimeout only sets Stream's
        if (!conns[i].connect(ip, (uint16_t)port, (int32_t)(timeout_ms ? timeout_ms : 3000))) return -111;  // ECONNREFUSED
#else
        conns[i].setTimeout(timeout_ms);
        if (!conns[i].connect(ip, (uint16_t)port)) return -111;  // ECONNREFUSED
#endif
        conn_used[i] = true;
        return (int32_t)i;
    }
    return -24;  // EMFILE
#else
    (void)host; (void)host_len; (void)port; (void)timeout_ms;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" int32_t vb_tls_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms,
                                  const char* ca, uint32_t ca_len) {
#if VEIN_HAS_WIFI
    if (ca_len == 0) return -22;  // EINVAL: there is no mode that skips checking the server
    if (WiFi.status() != WL_CONNECTED) return VEIN_NO_NETWORK;
    char name[254];
    if (!host_name(name, host, host_len)) return VEIN_UNKNOWN_HOST;
    IPAddress ip;
    if (!resolve(name, ip)) return VEIN_UNKNOWN_HOST;
    int slot = -1;
    for (int j = 0; j < VEIN_TLS_MAX; j++) {
        if (!tls_conns[j].client) {
            slot = j;
            break;
        }
    }
    if (slot < 0) return -24;  // EMFILE: both TLS connections are open

    if (timeout_ms < 1000) timeout_ms = 1000;  // a zero timeout would fail the handshake at once
#if defined(ESP32)
    // The handshake runs on the program's C stack and checks nothing itself: refuse rather than
    // overflow it.
    if (vein_host_stack_left() < 12u * 1024u) {
        net_say("tls: %s:%u needs 12 KB of C stack, which this program has not left", name, (unsigned)port);
        return -12;
    }
    // lwIP asks for the time a random 0 to 5 s after clock_start; give it that and two more, but no more
    // than that once it had its chance.
    while (!clock_set() && millis() - clock_asked_at < 7000) delay(50);
    if (!clock_set()) net_say("tls: no time from NTP, so the dates in %s's certificate are not checked", name);
#endif
#if !defined(ESP32)
    clock_start();
    unsigned long wait = timeout_ms < 5000 ? 5000 : (timeout_ms > 20000 ? 20000 : timeout_ms);
    unsigned long since = millis();
    while (!clock_set() && millis() - since < wait) delay(50);
    if (!clock_set()) {
        net_say("tls: no time from NTP for %s:%u, so its certificate cannot be checked", name, (unsigned)port);
        return -62;  // ETIME
    }
#endif

    forget_closed();
    VeinTls t = {};
#if defined(ESP32)
    // A 16.7 KB buffer, a smaller one, the certificates and the arithmetic on them, all of it in internal
    // RAM. A board with PSRAM has enough of that, as the program is elsewhere.
    tls_give_room();
    if (!tls_room_left()) {
        net_say("tls: %s:%u needs %u KB of RAM, %u KB free (largest block %u KB)", name, (unsigned)port,
                (unsigned)(VEIN_TLS_LEAST / 1024), (unsigned)(vein_free_memory() / 1024), (unsigned)(vein_largest_block() / 1024));
        tls_hold_room();
        return -12;
    }
#endif
    char* pem = (char*)malloc(ca_len + 1);
    if (pem) {
        memcpy(pem, ca, ca_len);
        pem[ca_len] = 0;
    }
#if defined(ESP32)
    t.client = pem ? new (std::nothrow) VeinTlsClient() : nullptr;
    if (!t.client) {
        free(pem);
        tls_hold_room();
        return -12;  // ENOMEM
    }
    t.client->setHandshakeTimeout((timeout_ms + 999) / 1000);
#else
    if (!pem) return -12;
    t.ca = new (std::nothrow) BearSSL::X509List(pem);
    free(pem);
    if (!t.ca) return -12;
    if (t.ca->getCount() == 0) {
        tls_free(t);
        return -22;  // the CA is not a PEM certificate
    }
    t.client = new (std::nothrow) VeinTlsClient();
    if (!t.client) {
        tls_free(t);
        return -12;
    }
    t.client->setTrustAnchors(t.ca);
    BearSSL::WiFiClientSecure::setTLSConnectTimeout((int)timeout_ms);  // the handshake
#endif
#if defined(ESP32)
    heap_caps_register_failed_alloc_callback(on_alloc_failed);
    alloc_watched = xTaskGetCurrentTaskHandle();
    alloc_failed = 0;
    int code = t.client->open(name, (uint16_t)port, (int32_t)timeout_ms, pem);
    bool connected = code == 0;
#else
    bool connected = t.client->connect(name, (uint16_t)port, (int32_t)((timeout_ms + 999) / 1000));  // TCP, in s
#endif
    if (!connected) {
        char why[120] = "";
#if defined(ESP32)
        if (code == 1) {
            snprintf(why, sizeof why, "nothing answers there");
        } else if (code == -1) {
            snprintf(why, sizeof why, "no answer to the handshake in time");
        } else if (code == -141 || alloc_failed) {  // -141: PSA_ERROR_INSUFFICIENT_MEMORY
            snprintf(why, sizeof why, "not enough RAM for the handshake (%u bytes more)", (unsigned)alloc_failed);
        } else if (code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && t.client->wrong != 0xFFFFFFFFu) {
            mbedtls_x509_crt_verify_info(why, sizeof why, "", t.client->wrong);
            for (char* line; (line = strchr(why, '\n'));) *line = line[1] ? ';' : 0;  // one line for each flag
        } else if (code == -0x50) {  // MBEDTLS_ERR_NET_CONN_RESET, another one it does not know
            snprintf(why, sizeof why, "the server hung up during the handshake");
        } else {
            mbedtls_strerror(code, why, sizeof why);
        }
#else
        int code = t.client->getLastSSLError(why, sizeof why);
#endif
        net_say("tls: %s:%u failed (%d): %s", name, (unsigned)port, code, why);
        tls_free(t);
        tls_hold_room();
        return -71;  // EPROTO: refused, or the handshake or the certificate check failed
    }
    tls_conns[slot] = t;
    return VEIN_TCP_MAX + slot;
#else
    (void)host; (void)host_len; (void)port; (void)timeout_ms; (void)ca; (void)ca_len;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" int32_t vb_tcp_send(uint32_t conn, const uint8_t* bytes, uint32_t len) {
#if VEIN_HAS_WIFI
    if (VeinTlsClient* t = tls_of(conn)) {
#if defined(ESP32)
        return client_send(*t, bytes, len, tls_write_most);
#else
        return client_send(*t, bytes, len);
#endif
    }
    if (!conn_ok(conn)) return VEIN_CLOSED;
    return client_send(conns[conn], bytes, len);
#else
    (void)conn; (void)bytes; (void)len;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" int32_t vb_tcp_recv(uint32_t conn, uint8_t* into, uint32_t cap, uint32_t timeout_ms) {
#if VEIN_HAS_WIFI
    if (VeinTlsClient* t = tls_of(conn)) return client_recv(*t, into, cap, timeout_ms);
    if (!conn_ok(conn)) return VEIN_CLOSED;
    return client_recv(conns[conn], into, cap, timeout_ms);
#else
    (void)conn; (void)into; (void)cap; (void)timeout_ms;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" void vb_tcp_close(uint32_t conn) {
#if VEIN_HAS_WIFI
    if (conn >= VEIN_TCP_MAX && conn < VEIN_TCP_MAX + VEIN_TLS_MAX) {
        tls_free(tls_conns[conn - VEIN_TCP_MAX]);
        tls_hold_room();
        return;
    }
    if (!conn_ok(conn)) return;
    conns[conn].stop();
    conn_used[conn] = false;
#else
    (void)conn;
#endif
}

uint32_t vein_net_tidy(bool tls) {
#if VEIN_HAS_WIFI
    if (tls) tls_warm_up();
    forget_closed();
#if defined(ESP32)
    tls_wanted = tls && !psramFound();
    tls_hold_room();
    if (!tls_wanted) return 0;
    // Besides the 16 that every program leaves; and 6 for the authority's certificate and what the program
    // allocates in the meantime.
    const uint32_t needs = VEIN_TLS_LEAST + 6u * 1024u - 16u * 1024u;
    if (!tls_room) return needs;
    return needs > VEIN_TLS_ROOM ? needs - VEIN_TLS_ROOM : 0;
#else
    return tls ? 24u * 1024u : 0;  // BearSSL's 40, less 16
#endif
#else
    (void)tls;
    return 0;
#endif
}

void vein_net_reset() {
#if VEIN_HAS_WIFI
#if defined(ESP32)
    tls_wanted = false;
#endif
    tls_give_room();
    for (uint32_t i = 0; i < VEIN_TCP_MAX + VEIN_TLS_MAX; i++) vb_tcp_close(i);
#endif
}

extern "C" int32_t vb_net_status(void) {
#if VEIN_HAS_WIFI
    return WiFi.status() == WL_CONNECTED ? 1 : 0;
#else
    return 0;
#endif
}

// ---- after a program ----

void vein_peripherals_reset() {
    for (uint32_t pin = 0; pin < VEIN_PIN_COUNT; pin++) {
        if (pwm_hz[pin] != 0) vb_pwm(pin, 0, 0);
    }
#if defined(ESP32)
    for (uint32_t pin = 0; pin < 64; pin++) {
        if (rmt_ready[pin]) rmtDeinit(pin);
        rmt_ready[pin] = false;
    }
#endif
    if (wire_started) Wire.end();
    wire_started = false;
    if (spi_started) SPI.end();
    spi_started = false;
}

// ---- encoder counters ----
//
// A quadrature encoder counted in hardware, every change of A and B (x4), so a knob turned fast
// loses nothing between the program's reads. ESP32, ESP32-S3 and C6: the pulse counter (PCNT),
// two channels as in ESP-IDF's rotary encoder example, with a 1 us glitch filter, and the
// driver accumulating past the unit's 16-bit limits. Pico: the pico-examples quadrature encoder
// PIO program, which needs A and B on neighbouring pins. Elsewhere (the ESP32-C3 has no PCNT)
// the program polls the pins instead.

#if defined(ESP32)
#include <soc/soc_caps.h>
#if SOC_PCNT_SUPPORTED && __has_include(<driver/pulse_cnt.h>)
#include <driver/gpio.h>
#include <driver/pulse_cnt.h>
#include <esp_idf_version.h>
#define VEIN_ENC_PCNT 1
#endif
#elif defined(ARDUINO_ARCH_RP2040)
#include <hardware/gpio.h>
#include <hardware/pio.h>
#define VEIN_ENC_PIO 1
#endif

#if defined(VEIN_ENC_PCNT) || defined(VEIN_ENC_PIO)
#define VEIN_ENC_MAX 4

struct VeinEncoder {
    bool used;
    uint32_t a, b;
#if defined(VEIN_ENC_PCNT)
    pcnt_unit_handle_t unit;
    pcnt_channel_handle_t chan_a, chan_b;
#else
    PIO pio;
    int pio_index;
    int sm;
    int sign;  // the program counts up when the higher pin leads; Vein counts up when A does
#endif
};
static VeinEncoder encoders[VEIN_ENC_MAX];

#if defined(VEIN_ENC_PCNT)
// Within the unit's 16 bits; the driver carries the count on past it (accum_count).
#define VEIN_PCNT_LIMIT 30000

static void enc_free(VeinEncoder& e) {
    if (e.unit) {
        pcnt_unit_stop(e.unit);
        pcnt_unit_disable(e.unit);
        if (e.chan_a) pcnt_del_channel(e.chan_a);
        if (e.chan_b) pcnt_del_channel(e.chan_b);
        pcnt_del_unit(e.unit);
    }
    e = VeinEncoder();
}

static int32_t enc_start(VeinEncoder& e, uint32_t a, uint32_t b) {
    pcnt_unit_config_t unit = {};
    unit.low_limit = -VEIN_PCNT_LIMIT;
    unit.high_limit = VEIN_PCNT_LIMIT;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0)
    unit.flags.accum_count = 1;
#endif
    if (pcnt_new_unit(&unit, &e.unit) != ESP_OK) {
        e.unit = nullptr;
        return -16;  // EBUSY: every unit is taken
    }
    pcnt_glitch_filter_config_t filter = {};
    filter.max_glitch_ns = 1000;
    pcnt_unit_set_glitch_filter(e.unit, &filter);
    // A's edges counted with B's level, and B's with A's: up when A leads.
    pcnt_chan_config_t on_a = {};
    on_a.edge_gpio_num = (int)a;
    on_a.level_gpio_num = (int)b;
    pcnt_chan_config_t on_b = {};
    on_b.edge_gpio_num = (int)b;
    on_b.level_gpio_num = (int)a;
    if (pcnt_new_channel(e.unit, &on_a, &e.chan_a) != ESP_OK || pcnt_new_channel(e.unit, &on_b, &e.chan_b) != ESP_OK) {
        enc_free(e);
        return -22;
    }
    pcnt_channel_set_edge_action(e.chan_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    pcnt_channel_set_level_action(e.chan_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_channel_set_edge_action(e.chan_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(e.chan_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    // Watch points at the limits are what let the driver accumulate.
    pcnt_unit_add_watch_point(e.unit, VEIN_PCNT_LIMIT);
    pcnt_unit_add_watch_point(e.unit, -VEIN_PCNT_LIMIT);
    gpio_pullup_en((gpio_num_t)a);
    gpio_pullup_en((gpio_num_t)b);
    if (pcnt_unit_enable(e.unit) != ESP_OK || pcnt_unit_clear_count(e.unit) != ESP_OK || pcnt_unit_start(e.unit) != ESP_OK) {
        enc_free(e);
        return -5;
    }
    return 0;
}

static int64_t enc_read(VeinEncoder& e) {
    int count = 0;
    pcnt_unit_get_count(e.unit, &count);
    return count;
}
#else
// pico-examples, pio/quadrature_encoder/quadrature_encoder.pio (Raspberry Pi, BSD-3-Clause),
// assembled. It must sit at address 0: `mov pc, isr` jumps into the table at 0-15 with the old
// and new pin states (old << 2 | new). Y holds the count, pushed to the RX FIFO without blocking
// on every loop.
static const uint16_t quad_code[24] = {
    0x000f,  //  0: jmp    15          (state 00, read 00)
    0x000e,  //  1: jmp    14          (00 -> 01: decrement)
    0x0015,  //  2: jmp    21          (00 -> 10: increment)
    0x000f,  //  3: jmp    15
    0x0015,  //  4: jmp    21          (01 -> 00)
    0x000f,  //  5: jmp    15
    0x000f,  //  6: jmp    15
    0x000e,  //  7: jmp    14          (01 -> 11)
    0x000e,  //  8: jmp    14          (10 -> 00)
    0x000f,  //  9: jmp    15
    0x000f,  // 10: jmp    15
    0x0015,  // 11: jmp    21          (10 -> 11)
    0x000f,  // 12: jmp    15
    0x0015,  // 13: jmp    21          (11 -> 01)
    0x008f,  // 14: jmp    y--, 15     (11 -> 10; decrement)
    0xa0c2,  // 15: mov    isr, y      (.wrap_target)
    0x8000,  // 16: push   noblock
    0x60c2,  // 17: out    isr, 2
    0x4002,  // 18: in     pins, 2
    0xa0e6,  // 19: mov    osr, isr
    0xa0a6,  // 20: mov    pc, isr
    0xa04a,  // 21: mov    y, !y       (increment: negate, decrement, negate)
    0x0097,  // 22: jmp    y--, 23
    0xa04a,  // 23: mov    y, !y       (.wrap)
};
static pio_program_t quad_program;  // filled in on first use
static int quad_users[NUM_PIOS];

static int32_t enc_start(VeinEncoder& e, uint32_t a, uint32_t b) {
    if (a >= NUM_BANK0_GPIOS || b >= NUM_BANK0_GPIOS) return VEIN_UNSUPPORTED;
    // `in pins, 2` reads the pin at `base` as bit 0: with B above A the program counts down when
    // A leads, with A above B up.
    uint base;
    int sign;
    if (b == a + 1) {
        base = a;
        sign = -1;
    } else if (a == b + 1) {
        base = b;
        sign = 1;
    } else {
        return VEIN_UNSUPPORTED;
    }
    quad_program.instructions = quad_code;
    quad_program.length = 24;
    quad_program.origin = 0;
    PIO pios[] = {
        pio0, pio1,
#if NUM_PIOS > 2
        pio2,
#endif
    };
    for (int i = 0; i < (int)(sizeof pios / sizeof pios[0]); i++) {
        PIO pio = pios[i];
        if (quad_users[i] == 0 && !pio_can_add_program(pio, &quad_program)) continue;
        int sm = pio_claim_unused_sm(pio, false);
        if (sm < 0) continue;
        if (quad_users[i] == 0) pio_add_program(pio, &quad_program);
        quad_users[i]++;
        pio_sm_set_consecutive_pindirs(pio, (uint)sm, base, 2, false);
        pio_gpio_init(pio, base);
        pio_gpio_init(pio, base + 1);
        gpio_pull_up(base);
        gpio_pull_up(base + 1);
        pio_sm_config c = pio_get_default_sm_config();
        sm_config_set_wrap(&c, 15, 23);
        sm_config_set_in_pins(&c, base);
        sm_config_set_in_shift(&c, false, false, 32);  // left, no autopush
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_NONE);
        sm_config_set_clkdiv(&c, 1.0f);  // sampling at the system clock: up to sysclk / 10 changes a second
        pio_sm_init(pio, (uint)sm, 0, &c);
        // pio_sm_init keeps X, Y and OSR: start the count at 0 and the last state at the pins
        pio_sm_exec(pio, (uint)sm, pio_encode_set(pio_y, 0));
        pio_sm_exec(pio, (uint)sm, pio_encode_in(pio_pins, 2));
        pio_sm_exec(pio, (uint)sm, pio_encode_mov(pio_osr, pio_isr));
        pio_sm_set_enabled(pio, (uint)sm, true);
        e.pio = pio;
        e.pio_index = i;
        e.sm = sm;
        e.sign = sign;
        return 0;
    }
    return -16;  // EBUSY: no PIO with a free state machine and room at address 0
}

static void enc_free(VeinEncoder& e) {
    if (e.pio) {
        pio_sm_set_enabled(e.pio, (uint)e.sm, false);
        pio_sm_unclaim(e.pio, (uint)e.sm);
        if (--quad_users[e.pio_index] == 0) pio_remove_program(e.pio, &quad_program, 0);
    }
    e = VeinEncoder();
}

// Drains the FIFO and takes one fresh push, as the example's quadrature_encoder_get_count does.
static int64_t enc_read(VeinEncoder& e) {
    uint n = pio_sm_get_rx_fifo_level(e.pio, (uint)e.sm) + 1;
    uint32_t v = 0;
    while (n-- > 0) v = pio_sm_get_blocking(e.pio, (uint)e.sm);
    return (int64_t)e.sign * (int64_t)(int32_t)v;
}
#endif
#endif

extern "C" int32_t vb_encoder_open(uint32_t a, uint32_t b) {
#if defined(VEIN_ENC_PCNT) || defined(VEIN_ENC_PIO)
    if (a == b || !valid_pin(a) || !valid_pin(b)) return -22;
    int slot = -1;
    for (int i = 0; i < VEIN_ENC_MAX; i++) {
        if (encoders[i].used && encoders[i].a == a && encoders[i].b == b) return i;
        if (!encoders[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return -16;
    VeinEncoder e = VeinEncoder();
    int32_t r = enc_start(e, a, b);
    if (r < 0) return r;
    e.used = true;
    e.a = a;
    e.b = b;
    encoders[slot] = e;
    return slot;
#else
    (void)a; (void)b;
    return VEIN_UNSUPPORTED;
#endif
}

extern "C" int64_t vb_encoder_count(uint32_t handle) {
#if defined(VEIN_ENC_PCNT) || defined(VEIN_ENC_PIO)
    if (handle >= VEIN_ENC_MAX || !encoders[handle].used) return 0;
    return enc_read(encoders[handle]);
#else
    (void)handle;
    return 0;
#endif
}

void vein_encoders_reset() {
#if defined(VEIN_ENC_PCNT) || defined(VEIN_ENC_PIO)
    for (int i = 0; i < VEIN_ENC_MAX; i++) {
        if (encoders[i].used) enc_free(encoders[i]);
    }
#endif
}
