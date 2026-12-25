#pragma once
#include <stdint.h>
enum clock_index { clk_sys = 5, clk_peri = 6 };
uint32_t clock_get_hz(enum clock_index clk_index);
