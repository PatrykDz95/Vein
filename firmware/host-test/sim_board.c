// A simulated board for vein-runner's portable core: a virtual microsecond clock that moves only
// when the program sleeps, scripted inputs, a BME280 and an SSD1306 on I2C, and a log of what
// the program did. Lets CI run real Blood programs through the same wasm3 glue as the firmware.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <unistd.h>
#include <poll.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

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
static int driven[PINS];  // set by a script event or a write: then a pull no longer decides the level
static event_t events[MAX_EVENTS];
static int n_events;
static uint64_t stop_at_us = UINT64_MAX;
static int pty_fd = -1;
static int realtime = 0;
static vp_magic pty_magic;
static int upload_waiting;  // VP_UPLOAD or VP_WIFI
static int64_t pulse_us[PINS];
static int dht_on;
static int ds_pin = -1;
static int ds_centi = 2500;
static int ds_state;
static int ds_cursor;
static uint8_t ds_pad[9];
static char connect_to[128];
static int offline;
#define TCP_MAX 4
static int tcp_fds[TCP_MAX] = {-1, -1, -1, -1};
static int bme280_on, ssd1306_on;
static int ds3231_on, lcd_on;
static uint8_t ds3231[0x13], ds3231_ptr;
// A 16x2 HD44780 behind a PCF8574 backpack at 0x27: its display memory, the address counter, and
// the first nibble of a byte that has not been completed yet.
static uint8_t lcd_ddram[128], lcd_ac, lcd_high, lcd_high_rs;
static int lcd_have_high;
static uint8_t bme[256];
static uint8_t bme_ptr;
static unsigned long oled_bytes;
static unsigned long pwm_freq[PINS], pwm_duty[PINS];

static void stamp(void) { printf("[%9.3fs] ", now_us / 1e6); }

// Hardware encoder counters, as the firmware's PCNT or PIO ones: every change of A or B counted
// (x4), up when A changes first.
#define ENC_MAX 4
static struct {
    int used;
    uint32_t a, b;
    int code;  // A as bit 1, B as bit 0
    int64_t count;
} encoders[ENC_MAX];

static int enc_code(uint32_t a, uint32_t b) { return (level_of[a] ? 2 : 0) | (level_of[b] ? 1 : 0); }

// Where a code sits in a cycle with A leading: 11, 01, 00, 10.
static int enc_phase(int code) { return code == 3 ? 0 : code == 1 ? 1 : code == 0 ? 2 : 3; }

static void enc_moved(uint32_t pin) {
    for (int i = 0; i < ENC_MAX; i++) {
        if (!encoders[i].used || (encoders[i].a != pin && encoders[i].b != pin)) continue;
        int code = enc_code(encoders[i].a, encoders[i].b);
        int p = enc_phase(encoders[i].code), q = enc_phase(code);
        if ((p + 1) % 4 == q) encoders[i].count++;
        else if ((q + 1) % 4 == p) encoders[i].count--;
        encoders[i].code = code;
    }
}

// Applies the scripted changes due by now, earliest first, so the encoder counters see each.
static void apply_due(void) {
    for (;;) {
        int first = -1;
        for (int i = 0; i < n_events; i++) {
            if (events[i].at_us <= now_us && (first < 0 || events[i].at_us < events[first].at_us)) first = i;
        }
        if (first < 0) return;
        event_t e = events[first];
        for (int i = first; i + 1 < n_events; i++) events[i] = events[i + 1];  // keeps the order of ties
        n_events--;
        if (e.pin >= PINS) continue;
        level_of[e.pin] = e.level;
        driven[e.pin] = 1;
        enc_moved(e.pin);
    }
}

void sim_schedule(uint32_t pin, int level, uint64_t at_us) {
    if (n_events < MAX_EVENTS) events[n_events++] = (event_t){at_us, pin, level};
}

void sim_stop_at(uint64_t at_us) { stop_at_us = at_us; }

void sim_set_pulse(uint32_t pin, int64_t us) {
    static int init;
    if (!init) {
        for (int i = 0; i < PINS; i++) pulse_us[i] = -1;
        init = 1;
    }
    if (pin < PINS && us >= 0) pulse_us[pin] = us;
}
void sim_enable_dht(void) { dht_on = 1; }
void sim_connect_to(const char* host_port) { snprintf(connect_to, sizeof connect_to, "%s", host_port); }
void sim_offline(void) { offline = 1; }

static uint8_t crc8(const uint8_t* p, int n) {
    uint8_t crc = 0;
    for (int i = 0; i < n; i++) {
        uint8_t x = p[i];
        for (int b = 0; b < 8; b++) {
            uint8_t mix = (crc ^ x) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
            x >>= 1;
        }
    }
    return crc;
}

void sim_enable_ds18b20(int pin, int centi) {
    ds_pin = pin;
    ds_centi = centi;
    int16_t raw = (int16_t)(centi * 16 / 100);
    uint8_t pad[9] = {(uint8_t)(raw & 0xFF), (uint8_t)((uint16_t)raw >> 8), 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0};
    pad[8] = crc8(pad, 8);
    memcpy(ds_pad, pad, 9);
}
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

// A DS3231 at 0x68 that reads 2026-12-25 03:50:19 (a Friday) at the start, its seconds moving
// with the simulated clock, 21.50 C.
void sim_enable_ds3231(void) {
    static const uint8_t start[7] = {0x19, 0x50, 0x03, 0x05, 0x25, 0x12, 0x26};
    ds3231_on = 1;
    memset(ds3231, 0, sizeof ds3231);
    memcpy(ds3231, start, 7);
    ds3231[0x11] = 21;
    ds3231[0x12] = 0x80;
}

void sim_enable_lcd(void) {
    lcd_on = 1;
    memset(lcd_ddram, ' ', sizeof lcd_ddram);
}

static uint8_t bcd(unsigned v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

// Seconds, minutes and hours from the start time plus the simulated time (within the day).
static void ds3231_tick(void) {
    unsigned t = 3 * 3600 + 50 * 60 + 19 + (unsigned)(now_us / 1000000);
    ds3231[0] = bcd(t % 60);
    ds3231[1] = bcd((t / 60) % 60);
    ds3231[2] = bcd((t / 3600) % 24);
}

// One byte for the LCD: a character (RS) at the address counter, or a command. A row is printed
// when its 16th column has been written.
static void lcd_byte(uint8_t v, int rs) {
    if (rs) {
        lcd_ddram[lcd_ac & 0x7F] = v;
        lcd_ac = (uint8_t)((lcd_ac + 1) & 0x7F);
        if (lcd_ac == 0x10 || lcd_ac == 0x50) {
            int row = lcd_ac == 0x50;
            stamp();
            printf("LCD row %d: \"%.16s\"\n", row, (const char*)&lcd_ddram[row ? 0x40 : 0]);
        }
    } else if (v & 0x80) {
        lcd_ac = v & 0x7F;
    } else if (v == 0x01) {
        memset(lcd_ddram, ' ', sizeof lcd_ddram);
        lcd_ac = 0;
    } else if (v == 0x02) {
        lcd_ac = 0;
    }
}

int32_t vb_pin_mode(uint32_t pin, uint32_t mode) {
    if (pin >= PINS) return -1;
    // An input nothing drives reads as its pull leaves it: high with a pull-up, low otherwise.
    if (!driven[pin] && (mode == 2 || mode == 3)) level_of[pin] = mode == 2;
    return 0;
}

int32_t vb_digital_write(uint32_t pin, uint32_t high) {
    if (pin >= PINS) return -1;
    level_of[pin] = high != 0;
    driven[pin] = 1;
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
    if (tx_len > 256 || rx_len > 256) return 1;  // as the boards: more than Wire's buffer holds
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
    if (addr == 0x68 && ds3231_on) {
        ds3231_tick();
        if (tx_len > 0) {
            ds3231_ptr = tx[0];
            for (uint32_t i = 1; i < tx_len; i++) ds3231[(ds3231_ptr + i - 1) % sizeof ds3231] = tx[i];
            if (tx_len > 1) ds3231_ptr = (uint8_t)((ds3231_ptr + tx_len - 1) % sizeof ds3231);
        }
        for (uint32_t i = 0; i < rx_len; i++) rx[i] = ds3231[(ds3231_ptr + i) % sizeof ds3231];
        return 0;
    }
    if (addr == 0x27 && lcd_on) {
        // A nibble is three port writes: data, data with EN (0x04), data. Other writes set the
        // backlight or the lines alone.
        if (tx_len == 3 && (tx[1] & 0x04)) {
            uint8_t nibble = tx[0] & 0xF0;
            int rs = tx[0] & 0x01;
            if (!lcd_have_high) {
                lcd_high = nibble;
                lcd_high_rs = (uint8_t)rs;
                lcd_have_high = 1;
            } else {
                lcd_have_high = 0;
                lcd_byte((uint8_t)(lcd_high | (nibble >> 4)), lcd_high_rs);
            }
        }
        memset(rx, 0xFF, rx_len);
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
    (void)cs; (void)mode; (void)tx;
    if (speed_hz == 0) return 22;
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
        upload_waiting = vp_magic_feed(&pty_magic, b);
    }
    return upload_waiting || now_us >= stop_at_us;
}

int64_t vb_pulse_in(uint32_t pin, uint32_t level, uint32_t timeout_us) {
    (void)level;
    if (pin >= PINS) return -1;
    sim_set_pulse(PINS, -1);  // makes sure the table is set up
    int64_t us = pulse_us[pin];
    now_us += us < 0 ? timeout_us : (uint64_t)us;
    return us < 0 ? -1 : us;
}

int32_t vb_dht(uint32_t pin, uint32_t model, uint8_t* frame) {
    (void)pin;
    (void)model;
    now_us += 25000;
    if (!dht_on) return -1;
    const uint8_t f[5] = {0x02, 0x29, 0x00, 0xE1, 0x0C};  // 55.3 %, 22.5 C
    memcpy(frame, f, 5);
    return 0;
}

int32_t vb_ws2812(uint32_t pin, const uint8_t* grb, uint32_t len) {
    stamp();
    printf("STRIP %u: %u LEDs", pin, len / 3);
    for (uint32_t i = 0; i + 2 < len && i < 8 * 3; i += 3) printf(" %02x%02x%02x", grb[i + 1], grb[i], grb[i + 2]);
    printf("\n");
    return 0;
}

int32_t vb_ow_reset(uint32_t pin) {
    now_us += 960;
    if ((int)pin != ds_pin) return 0;
    ds_state = 1;
    return 1;
}

int32_t vb_ow_write(uint32_t pin, const uint8_t* bytes, uint32_t len, uint32_t power) {
    (void)power;
    if ((int)pin != ds_pin) return 0;
    for (uint32_t i = 0; i < len; i++) {
        if (ds_state == 1) ds_state = bytes[i] == 0xCC ? 2 : 0;
        else if (ds_state == 2) {
            ds_state = bytes[i] == 0xBE ? 3 : 0;
            ds_cursor = 0;
        }
    }
    return 0;
}

int32_t vb_ow_read(uint32_t pin, uint8_t* bytes, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        bytes[i] = ((int)pin == ds_pin && ds_state == 3 && ds_cursor < 9) ? ds_pad[ds_cursor++] : 0xFF;
    }
    return 0;
}

// Real sockets: a program on the simulated board can talk to servers on this machine.
int32_t vb_tcp_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms) {
    (void)timeout_ms;
    if (offline) return -2;
    char name[256], service[16];
    if (connect_to[0]) {
        snprintf(name, sizeof name, "%s", connect_to);
        char* colon = strrchr(name, ':');
        if (!colon) return -3;
        *colon = 0;
        snprintf(service, sizeof service, "%s", colon + 1);
    } else {
        if (host_len >= sizeof name) return -3;
        memcpy(name, host, host_len);
        name[host_len] = 0;
        snprintf(service, sizeof service, "%u", port);
    }
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(name, service, &hints, &res) != 0 || !res) return -3;
    int fd = socket(res->ai_family, SOCK_STREAM, 0);
    int ok = fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen) == 0;
    freeaddrinfo(res);
    if (!ok) {
        if (fd >= 0) close(fd);
        return -111;
    }
    for (int i = 0; i < TCP_MAX; i++) {
        if (tcp_fds[i] < 0) {
            tcp_fds[i] = fd;
            return i;
        }
    }
    close(fd);
    return -24;
}

// A test double for TLS: plain TCP to the same place, so a program's TLS path can be run against
// fake_broker.py; it says what a real board would have checked the server against.
int32_t vb_tls_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms, const char* ca,
                       uint32_t ca_len) {
    (void)ca;
    if (ca_len == 0) return -22;
    stamp();
    printf("tls: %.*s:%u with a CA of %u bytes (plain TCP in the sim)\n", (int)host_len, host, port, ca_len);
    return vb_tcp_connect(host, host_len, port, timeout_ms);
}

int32_t vb_tcp_send(uint32_t conn, const uint8_t* bytes, uint32_t len) {
    if (conn >= TCP_MAX || tcp_fds[conn] < 0) return -4;
    while (len > 0) {
        ssize_t n = send(tcp_fds[conn], bytes, len, MSG_NOSIGNAL);
        if (n <= 0) return -4;
        bytes += n;
        len -= (uint32_t)n;
    }
    return 0;
}

int32_t vb_tcp_recv(uint32_t conn, uint8_t* into, uint32_t cap, uint32_t timeout_ms) {
    if (conn >= TCP_MAX || tcp_fds[conn] < 0) return -4;
    struct pollfd p = {tcp_fds[conn], POLLIN, 0};
    int ready = poll(&p, 1, (int)timeout_ms);
    now_us += ready > 0 ? 0 : (uint64_t)timeout_ms * 1000;
    if (ready <= 0) return 0;
    ssize_t n = recv(tcp_fds[conn], into, cap, 0);
    return n > 0 ? (int32_t)n : -4;
}

void vb_tcp_close(uint32_t conn) {
    if (conn >= TCP_MAX || tcp_fds[conn] < 0) return;
    close(tcp_fds[conn]);
    tcp_fds[conn] = -1;
}

int32_t vb_net_status(void) { return offline ? 0 : 1; }

static int woke;
void sim_woke(void) { woke = 1; }
int32_t vb_deep_sleep(uint64_t us) {
    (void)us;
    return 0;  // the host ends the run and reports it
}
int32_t vb_wake_reason(void) { return woke; }

int32_t vb_encoder_open(uint32_t a, uint32_t b) {
    if (a >= PINS || b >= PINS || a == b) return -22;
    apply_due();
    int slot = -1;
    for (int i = 0; i < ENC_MAX; i++) {
        if (encoders[i].used && encoders[i].a == a && encoders[i].b == b) return i;
        if (!encoders[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return -16;
    // Pull-ups on: an input nothing drives reads high.
    if (!driven[a]) level_of[a] = 1;
    if (!driven[b]) level_of[b] = 1;
    encoders[slot].used = 1;
    encoders[slot].a = a;
    encoders[slot].b = b;
    encoders[slot].code = enc_code(a, b);
    encoders[slot].count = 0;
    stamp();
    printf("encoder counter %d on GPIO %u and %u\n", slot, a, b);
    return slot;
}

int64_t vb_encoder_count(uint32_t handle) {
    apply_due();
    if (handle >= ENC_MAX || !encoders[handle].used) return 0;
    return encoders[handle].count;
}
