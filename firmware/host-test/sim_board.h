#ifndef SIM_BOARD_H
#define SIM_BOARD_H
#include <stdint.h>
void sim_schedule(uint32_t pin, int level, uint64_t at_us);
void sim_stop_at(uint64_t at_us);
void sim_enable_bme280(void);
void sim_enable_ssd1306(void);
uint64_t sim_now_us(void);
unsigned long sim_oled_bytes(void);
#include <stddef.h>
// Most heap in use while the program slept (glibc only); includes the program's own bytes.
size_t sim_heap_peak(void);
#endif
