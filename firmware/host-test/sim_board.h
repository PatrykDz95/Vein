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
// Serial console on a pseudo-terminal: logs go there too, uploads are spotted while running.
void sim_use_pty(int fd);
int sim_upload_waiting(void);
void sim_upload_clear(void);
// Sleeps for real, so a program on the simulated board keeps the board's pace.
void sim_realtime(int on);
#endif
