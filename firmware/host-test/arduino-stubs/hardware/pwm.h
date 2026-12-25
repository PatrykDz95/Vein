#pragma once
// The pico-sdk PWM calls vein-runner uses, for the syntax checks only.
#include <stdbool.h>
#include <stdint.h>
typedef unsigned int uint;
#define NUM_PWM_SLICES 8
uint pwm_gpio_to_slice_num(uint gpio);
uint pwm_gpio_to_channel(uint gpio);
void pwm_set_clkdiv_int_frac(uint slice_num, uint8_t integer, uint8_t fract);
void pwm_set_wrap(uint slice_num, uint16_t wrap);
void pwm_set_chan_level(uint slice_num, uint chan, uint16_t level);
void pwm_set_enabled(uint slice_num, bool enabled);
