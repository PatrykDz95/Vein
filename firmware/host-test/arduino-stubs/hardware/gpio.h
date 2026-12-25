#pragma once
// The pico-sdk GPIO calls vein-runner uses, for the syntax checks only.
typedef unsigned int uint;
#ifndef NUM_BANK0_GPIOS
#define NUM_BANK0_GPIOS 30
#endif
enum gpio_function { GPIO_FUNC_PWM = 4, GPIO_FUNC_SIO = 5 };
void gpio_pull_up(uint gpio);
void gpio_put(uint gpio, bool value);
void gpio_set_function(uint gpio, enum gpio_function fn);
