// What a board must provide to vein-runner. vein_board_arduino.cpp implements it with the
// Arduino API; the host test harness implements it with a simulated board.
#ifndef VEIN_BOARD_H
#define VEIN_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Modes as Vein sends them: 0 input, 1 output, 2 input pull-up, 3 input pull-down.
// Each returns 0 on success or -1 for a pin the board does not have.
int32_t vb_pin_mode(uint32_t pin, uint32_t mode);
int32_t vb_digital_write(uint32_t pin, uint32_t high);
// 0 or 1; -1 for a pin the board does not have.
int32_t vb_digital_read(uint32_t pin);
// PWM at freq_hz with duty out of 65535; freq_hz 0 stops it and drives the pin low.
int32_t vb_pwm(uint32_t pin, uint32_t freq_hz, uint32_t duty);
// Writes tx (if any), then reads rx (if any) after a repeated start. 0 on success, else
// Arduino's endTransmission codes: 2 when the address is not acknowledged.
int32_t vb_i2c(uint32_t addr, const uint8_t* tx, uint32_t tx_len, uint8_t* rx, uint32_t rx_len);
// Full duplex with chip select cs low around it; tx and rx have len bytes each.
int32_t vb_spi(uint32_t cs, uint32_t speed_hz, uint32_t mode, const uint8_t* tx, uint8_t* rx, uint32_t len);
int32_t vb_analog_read(uint32_t pin);
uint32_t vb_analog_bits(void);
// Microseconds since start, never wrapping.
uint64_t vb_micros(void);
// Sleeps; the runner never asks for more than 10 ms at once, so it can poll between slices.
void vb_sleep_us(uint64_t us);
// Writes one line to the console.
void vb_log(const char* text, uint32_t len);
// Built-in LED pin, or -1.
int32_t vb_led_pin(void);
// Checks the console for an incoming upload without blocking. Non-zero stops the program.
int vb_poll(void);

// Microsecond devices (negative codes as in vein_abi.h).
// Length of the next pulse at level, in microseconds, or -1 within timeout_us.
int64_t vb_pulse_in(uint32_t pin, uint32_t level, uint32_t timeout_us);
// One DHT11 (model 11) or DHT22 (22) frame into frame[0..5]: 0, or -1 when it did not answer.
int32_t vb_dht(uint32_t pin, uint32_t model, uint8_t* frame);
// WS2812 colours, 3 bytes (green, red, blue) per LED.
int32_t vb_ws2812(uint32_t pin, const uint8_t* grb, uint32_t len);
// 1-Wire: reset (1 presence, 0 none), write bytes LSB first (power: drive high afterwards), read.
int32_t vb_ow_reset(uint32_t pin);
int32_t vb_ow_write(uint32_t pin, const uint8_t* bytes, uint32_t len, uint32_t power);
int32_t vb_ow_read(uint32_t pin, uint8_t* bytes, uint32_t len);

// TCP over the board's network. Connect returns a handle >= 0; recv returns bytes read, 0 when
// nothing came within timeout_ms (the runner asks for at most 10 ms at once), -4 once closed.
int32_t vb_tcp_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms);
int32_t vb_tcp_send(uint32_t conn, const uint8_t* bytes, uint32_t len);
int32_t vb_tcp_recv(uint32_t conn, uint8_t* into, uint32_t cap, uint32_t timeout_ms);
void vb_tcp_close(uint32_t conn);
// TLS over the board's network, checking the server's certificate against `ca` (PEM, one or more
// certificates; required). Returns a handle that vb_tcp_send/recv/close take, like a TCP one.
int32_t vb_tls_connect(const char* host, uint32_t host_len, uint32_t port, uint32_t timeout_ms,
                       const char* ca, uint32_t ca_len);
// 1 on a network, 0 not.
int32_t vb_net_status(void);

// Deep sleep for `us` microseconds: the board powers down and starts afresh when it wakes, running
// the saved program again. Returns only where it cannot sleep: -38, or 0 on a simulated board,
// where the run then ends.
int32_t vb_deep_sleep(uint64_t us);
// Why the board started: 0 power-on or reset, 1 waking from deep sleep.
int32_t vb_wake_reason(void);

// A hardware counter for the quadrature encoder on pins a and b (pull-ups on): a handle, the same
// one again for the same pins; -38 where the board has no counter for them, -16 when every
// counter is taken, -22 for pins it cannot use. Counting is x4 (every change of A or B), up when
// A changes first.
int32_t vb_encoder_open(uint32_t a, uint32_t b);
// The count since the counter started; 0 for a handle never given out.
int64_t vb_encoder_count(uint32_t handle);

#ifdef __cplusplus
}
#endif

#endif
