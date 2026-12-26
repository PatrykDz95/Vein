// Between vein_board_arduino.cpp and vein-runner.ino.
#pragma once
#include <Arduino.h>

#if defined(ESP32) || defined(ARDUINO_RASPBERRY_PI_PICO_W) || defined(ARDUINO_RASPBERRY_PI_PICO_2W)
#define VEIN_HAS_WIFI 1
#else
#define VEIN_HAS_WIFI 0
#endif

#define VEIN_RUNNER_VERSION "0.3.0"

// The TCP port vein-runner takes uploads on.
#define VEIN_UPLOAD_PORT 4242

// Starts the serial console: Serial and, on an ESP32-C3, C6 or S3 whose Serial is UART0, the chip's
// own USB port too. vb_log writes to all of them and to a connected uploader.
void vein_console_begin(unsigned long baud);

// What arrived on the serial console or the network: VP_UPLOAD, VP_WIFI, VP_IMPROV or 0, and where from.
int vein_pending_kind();
Stream* vein_pending_stream();
void vein_pending_clear();
#if VEIN_HAS_WIFI
// What a browser asks for with VP_IMPROV: VI_CONNECT, with the network in *r, or VI_NETWORKS. What takes
// no time is answered on the spot, while the program runs.
int vein_improv_asked(const struct vi_reader** r);
void vein_improv_write(void* stream, const uint8_t* bytes, size_t len);
#endif
// Says that Wi-Fi was told to connect. From when it is up, however late (vb_poll looks), the board
// takes uploads over the network, announces itself over mDNS as vein-xxxxxx.local with the service
// _vein._tcp, and asks for the time.
void vein_net_watch();
// Whether the network is up; the first time it is, starts all that and logs the address.
bool vein_net_check();

// Memory: free heap now, the largest block one allocation can get (0 where unknown), and the
// lowest free heap seen since vein_memory_reset, sampled as the program polls. A program that
// takes the heap below 16 KB gets one warning in the log.
uint32_t vein_free_memory();
uint32_t vein_largest_block();
void vein_memory_reset();
uint32_t vein_memory_lowest();

// Closes every TCP connection a program left open, so the next program has the whole pool.
void vein_net_reset();

// Has the network forget the connections closed lately, whose traces break up the free memory. For a
// program that makes TLS connections (`tls`) also makes at once what the first of them would make and
// keep, and sets room aside for one until vein_net_reset. To be called just before a program gets its
// memory. Returns how much RAM such a program should leave free for its connection all the same.
uint32_t vein_net_tidy(bool tls);

// Frees the encoder counters a program started (PCNT units, PIO state machines).
void vein_encoders_reset();

// Gives back the PWM channels, the RMT channels of LED strips, I2C and SPI after a program: a
// servo or motor stops, and the drivers' memory (3 KB for I2C on an ESP32, in the middle of its
// largest block) is free for the next one. Plain outputs keep their level, as on an Arduino.
void vein_peripherals_reset();
