// Runs a Blood program (WebAssembly) on the board with wasm3.
#ifndef VEIN_HOST_H
#define VEIN_HOST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VEIN_RUN_RETURNED = 0,  // vein_main returned; code holds its value
    VEIN_RUN_STOPPED = 1,   // stopped because an upload is waiting (vb_poll)
    VEIN_RUN_TRAP = 2,      // the program trapped; message says why
    VEIN_RUN_BAD_MODULE = 3, // not a program for this firmware; message says why
    VEIN_RUN_TOO_DEEP = 4   // compiling vein_main took more C stack than there is; nothing of it ran
} vein_run_status;

typedef struct {
    vein_run_status status;
    int32_t code;
    uint32_t memory_bytes;  // the program's linear memory when it ended
    char message[96];
} vein_run_result;

// wasm3's operand stack for the program, in bytes. The examples use 3 KB at most.
#ifndef VEIN_WASM3_STACK
#if defined(ESP32) && !defined(BOARD_HAS_PSRAM)
#define VEIN_WASM3_STACK (6 * 1024)
#else
#define VEIN_WASM3_STACK (8 * 1024)
#endif
#endif

// How much memory the program's stack and constants take from the start: the end of its last data
// segment. 0 when the module has none, or cannot be read.
uint32_t vein_host_static_memory(const uint8_t* wasm, size_t len);

// The low end of the stack the next vein_host_run calls will run on, or NULL when unknown. With
// it, wasm3 traps with "stack overflow" before the program runs past the end of that stack.
void vein_host_set_stack(void* low_end);

// Bytes of that stack below the caller, or 0xFFFFFFFF when unknown: for board functions that need
// much of it, such as a TLS handshake.
uint32_t vein_host_stack_left(void);

// The most linear memory the next vein_host_run calls give a program, in bytes, or 0 for no limit.
// A WebAssembly page is 64 KB, more than a small board may have in one piece, and most programs
// touch a fraction of it: with a limit the page is backed by that much only, and a program that
// goes past it traps, saying so.
void vein_host_set_memory_limit(uint32_t bytes);
// The same after a run: less if the board had less in one piece.
uint32_t vein_host_memory_limit(void);

// Called, if set, when a program has ended and before its memory is freed: the runner notes how
// little was left. (Sampling only as programs poll missed the ones that end without polling.)
extern void (*vein_host_before_free)(void);

// Runs vein_main of the module in wasm[0..len). The bytes must stay valid during the call.
void vein_host_run(const uint8_t* wasm, size_t len, vein_run_result* out);

#ifdef __cplusplus
}
#endif

#endif
