// A simulated board for vein-runner's portable core: a virtual microsecond clock that moves only
// when the program sleeps, scripted inputs, a BME280 and an SSD1306 on I2C, and a log of what
// the program did. Lets CI run real Blood programs through the same wasm3 glue as the firmware.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <unistd.h>
#include <poll.h>

#include "sim_board.h"
#include "vein_board.h"
#include "vein_proto.h"

#define PINS 128
#define MAX_EVENTS 64

typedef struct {
    uint64_t at_us;
    uint32_t pin;
    int level;
} event_t;

static uint64_t now_us;
static int level_of[PINS];
static event_t events[MAX_EVENTS];
static int n_events;
static uint64_t stop_at_us = UINT64_MAX;
static int pty_fd = -1;
static int realtime = 0;
static vp_magic pty_magic;
static int upload_waiting;
static int bme280_on, ssd1306_on;
static uint8_t bme[256];
static uint8_t bme_ptr;
static unsigned long oled_bytes;
static unsigned long pwm_freq[PINS], pwm_duty[PINS];

static void stamp(void) { printf("[%9.3fs] ", now_us / 1e6); }

static void apply_due(void) {
    for (int i = 0; i < n_events; i++) {
        if (events[i].at_us <= now_us && events[i].pin < PINS) {
            level_of[events[i].pin] = events[i].level;
            events[i] = events[--n_events];
            i--;
        }
    }
}

void sim_schedule(uint32_t pin, int level, uint64_t at_us) {
    if (n_events < MAX_EVENTS) events[n_events++] = (event_t){at_us, pin, level};
}

void sim_stop_at(uint64_t at_us) { stop_at_us = at_us; }
void sim_use_pty(int fd) { pty_fd = fd; }
void sim_realtime(int on) { realtime = on; }
int sim_upload_waiting(void) { return upload_waiting; }
void sim_upload_clear(void) { upload_waiting = 0; pty_magic.matched = 0; }
uint64_t sim_now_us(void) { return now_us; }
unsigned long sim_oled_bytes(void) { return oled_bytes; }

// The BMP280 datasheet's example calibration; raw readings that give 25.08 C and 1006.53 hPa.
void sim_enable_bme280(void) {
    static const int16_t tp[12] = {27504, 26435, -1000, (int16_t)36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000};
    bme280_on = 1;
    memset(bme, 0, sizeof bme);
    for (int i = 0; i < 12; i++) {
        uint16_t v = (uint16_t)tp[i];
        bme[0x88 + 2 * i] = v & 0xFF;
        bme[0x89 + 2 * i] = v >> 8;
    }
    bme[0xA1] = 75;
    bme[0xD0] = 0x60;
    const uint8_t h[7] = {0x6A, 0x01, 0x00, 0x13, 0x29, 0x03, 30};
    memcpy(&bme[0xE1], h, 7);
    const uint8_t raw[8] = {0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x75, 0x30};
    memcpy(&bme[0xF7], raw, 8);
}

void sim_enable_ssd1306(void) { ssd1306_on = 1; }

int32_t vb_pin_mode(uint32_t pin, uint32_t mode) {
    (void)mode;
    return pin < PINS ? 0 : -1;
}

int32_t vb_digital_write(uint32_t pin, uint32_t high) {
    if (pin >= PINS) return -1;
    level_of[pin] = high != 0;
    stamp();
    printf("GPIO %u -> %u\n", pin, high != 0);
    return 0;
}

int32_t vb_digital_read(uint32_t pin) {
    if (pin >= PINS) return -1;
    apply_due();
    return level_of[pin];
}

int32_t vb_pwm(uint32_t pin, uint32_t freq_hz, uint32_t duty) {
    if (pin >= PINS) return -1;
    pwm_freq[pin] = freq_hz;
    pwm_duty[pin] = duty;
    stamp();
    printf("PWM %u: %u Hz, duty %u/65535\n", pin, freq_hz, duty);
    return 0;
}

int32_t vb_i2c(uint32_t addr, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len) {
    if (addr == 0x76 && bme280_on) {
        if (tx_len > 0) {
            bme_ptr = tx[0];
            for (uint32_t i = 1; i < tx_len; i++) bme[(uint8_t)(bme_ptr + i - 1)] = tx[i];
            if (tx_len > 1) bme_ptr = (uint8_t)(bme_ptr + tx_len - 1);
        }
        for (uint32_t i = 0; i < rx_len; i++) rx[i] = bme[(uint8_t)(bme_ptr + i)];
        bme_ptr = (uint8_t)(bme_ptr + rx_len);
        return 0;
    }
    if (addr == 0x3C && ssd1306_on) {
        if (tx_len > 0 && tx[0] == 0x40) oled_bytes += tx_len - 1;
        memset(rx, 0, rx_len);
        return 0;
    }
    return 2;
}

int32_t vb_spi(uint32_t cs, uint32_t speed_hz, uint32_t mode, const uint8_t* tx, uint8_t* rx, uint32_t len) {
    (void)cs; (void)speed_hz; (void)mode; (void)tx;
    memset(rx, 0, len);
    return 0;
}

int32_t vb_analog_read(uint32_t pin) { return pin < PINS ? 2048 : -1; }
uint32_t vb_analog_bits(void) { return 12; }
uint64_t vb_micros(void) { return now_us; }

static size_t heap_peak;
static void sample_heap(void) {
    struct mallinfo2 mi = mallinfo2();
    if (mi.uordblks > heap_peak) heap_peak = mi.uordblks;
}
size_t sim_heap_peak(void) { return heap_peak; }

void vb_sleep_us(uint64_t us) {
    if (realtime) usleep((useconds_t)us);
    now_us += us;
    apply_due();
    sample_heap();
}

void vb_log(const char* text, uint32_t len) {
    stamp();
    printf("log: %.*s\n", (int)len, text);
    fflush(stdout);
    if (pty_fd >= 0) {  // like the board's serial console
        if (write(pty_fd, text, len) < 0 || write(pty_fd, "\n", 1) < 0) return;
    }
}

int32_t vb_led_pin(void) { return 2; }

int vb_poll(void) {
    while (pty_fd >= 0 && !upload_waiting) {
        struct pollfd p = {pty_fd, POLLIN, 0};
        uint8_t b;
        if (poll(&p, 1, 0) <= 0 || read(pty_fd, &b, 1) != 1) break;
        if (vp_magic_feed(&pty_magic, b)) upload_waiting = 1;
    }
    return upload_waiting || now_us >= stop_at_us;
}
