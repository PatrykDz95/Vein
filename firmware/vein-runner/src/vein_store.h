// Where uploaded programs and Wi-Fi settings live across resets.
//
// The program is saved to flash as raw bytes and runs from there, mapped into memory, so it takes
// no RAM. ESP32: in the partition named "spiffs", and Wi-Fi settings go to NVS. RP2040 and RP2350:
// both in the part of flash the core sets aside for a file system. Other boards keep nothing.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Finds the storage; false if there is none, and then programs last until the next reset.
// `max_program` is the largest program the runner takes.
bool vein_store_begin(uint32_t max_program);

// The saved program, or nullptr. Valid until vein_store_release or the next vein_store_adopt.
const uint8_t* vein_store_program(uint32_t* len);

// Takes a program received into `bytes` (malloc'd): saves it and returns where to run it from,
// which is flash, `bytes` being freed. If it cannot be saved, returns `bytes`, and
// the program runs from RAM until the next reset; *saved says which.
const uint8_t* vein_store_adopt(uint8_t* bytes, uint32_t len, bool* saved);

// The same for a program too big for the RAM that is free, straight to flash in pieces: begin, put
// each piece in order, end, which returns where to run it from, or nullptr. It takes the place of
// the saved program from `begin` on, so if it breaks off there is none.
bool vein_store_direct_begin(uint32_t len);
bool vein_store_direct_put(uint32_t at, const uint8_t* bytes, uint32_t len);
const uint8_t* vein_store_direct_end(uint32_t len);

// Lets go of the current program: unmaps it, or frees the RAM copy.
void vein_store_release();

bool vein_store_save_wifi(const char* ssid, const char* pass);
// The saved Wi-Fi settings, as C strings; false if there are none.
bool vein_store_wifi(char* ssid, size_t ssid_cap, char* pass, size_t pass_cap);

// Whether programs can be saved at all.
bool vein_store_works();
