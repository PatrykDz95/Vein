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

#ifdef __cplusplus
}
#endif

#endif
