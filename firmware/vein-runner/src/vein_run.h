// Runs a program on a C stack of its own, sized for the board.
//
// Where the compiler cannot make tail calls (Xtensa: ESP32, ESP32-S3; Cortex-M0+: RP2040) wasm3
// bounces between operations through a dispatch loop (wasm3/m3_exec_defs.h), so programs need
// about what they do with tail calls (RISC-V: ESP32-C3, C6; Cortex-M33: RP2350). The Arduino loop
// task's or core's stack is too small either way, so the program gets a stack allocated for it:
// a FreeRTOS task on ESP32, a stack switch on RP2040 and RP2350. wasm3 is told where that stack
// ends and checks it at calls, loops and before compiling, so a program that needs more traps
// ("out of C stack") with a margin left for what runs between checks. Below the stack, the
// ESP32's stack canary and the Pico 2's MSPLIM stop the board (and the crash guard keeps it from
// restarting the program), while an RP2040 has no guard.
#pragma once
#include <stddef.h>
#include <stdint.h>

extern "C" {
#include "vein_host.h"
}

typedef struct {
    uint32_t size;  // bytes of C stack the program got; 0: it ran on the caller's stack
    uint32_t used;  // the most of it the program used
    uint32_t memory_limit;  // bytes of its 64 KB page the program got, when RAM is short; else 0
} vein_stack_report;

// `spare`: how much RAM to leave free besides what every program leaves (vein_net_tidy).
void vein_run(const uint8_t* wasm, size_t len, uint32_t spare, vein_run_result* out, vein_stack_report* stack);

// Whether a program makes TLS connections.
bool vein_uses_tls(const uint8_t* wasm, size_t len);
