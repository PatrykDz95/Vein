#ifndef SIM_BOARD_H
#define SIM_BOARD_H
#include <stdint.h>
void sim_schedule(uint32_t pin, int level, uint64_t at_us);
void sim_stop_at(uint64_t at_us);
void sim_enable_bme280(void);
void sim_enable_ssd1306(void);
void sim_enable_ds3231(void);
void sim_enable_lcd(void);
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
// Devices: a pulse pulse_in measures on pin, a DHT22, a DS18B20 at centi-degrees.
void sim_set_pulse(uint32_t pin, int64_t us);
void sim_enable_dht(void);
void sim_enable_ds18b20(int pin, int centi);
// Sends every TCP connection to host:port instead of where the program asked; or no network.
void sim_connect_to(const char* host_port);
void sim_offline(void);
// The board reports that it woke from deep sleep.
void sim_woke(void);
#endif
