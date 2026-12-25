#pragma once
// The pico-sdk PIO calls vein-runner uses, for the syntax checks only.
#include <stdbool.h>
#include <stdint.h>
typedef unsigned int uint;
typedef struct pio_hw* PIO;
extern PIO pio0, pio1;
#define NUM_PIOS 2
#ifndef NUM_BANK0_GPIOS
#define NUM_BANK0_GPIOS 30
#endif
typedef struct {
    const uint16_t* instructions;
    uint8_t length;
    int8_t origin;
} pio_program_t;
typedef struct { uint32_t clkdiv, execctrl, shiftctrl, pinctrl; } pio_sm_config;
enum pio_fifo_join { PIO_FIFO_JOIN_NONE = 0, PIO_FIFO_JOIN_TX = 1, PIO_FIFO_JOIN_RX = 2 };
bool pio_can_add_program(PIO pio, const pio_program_t* program);
uint pio_add_program(PIO pio, const pio_program_t* program);
int pio_claim_unused_sm(PIO pio, bool required);
void pio_sm_set_enabled(PIO pio, uint sm, bool enabled);
void pio_gpio_init(PIO pio, uint pin);
int pio_sm_set_consecutive_pindirs(PIO pio, uint sm, uint pin_base, uint pin_count, bool is_out);
pio_sm_config pio_get_default_sm_config(void);
void sm_config_set_wrap(pio_sm_config* c, uint wrap_target, uint wrap);
void sm_config_set_sideset(pio_sm_config* c, uint bit_count, bool optional, bool pindirs);
void sm_config_set_sideset_pins(pio_sm_config* c, uint sideset_base);
void sm_config_set_out_shift(pio_sm_config* c, bool shift_right, bool autopull, uint pull_threshold);
void sm_config_set_fifo_join(pio_sm_config* c, enum pio_fifo_join join);
void sm_config_set_clkdiv(pio_sm_config* c, float div);
int pio_sm_init(PIO pio, uint sm, uint initial_pc, const pio_sm_config* config);
void pio_sm_put_blocking(PIO pio, uint sm, uint32_t data);
bool pio_sm_is_tx_fifo_empty(PIO pio, uint sm);
void pio_sm_unclaim(PIO pio, uint sm);
void pio_remove_program(PIO pio, const pio_program_t* program, uint loaded_offset);
void sm_config_set_in_pins(pio_sm_config* c, uint in_base);
void sm_config_set_in_shift(pio_sm_config* c, bool shift_right, bool autopush, uint push_threshold);
uint pio_sm_get_rx_fifo_level(PIO pio, uint sm);
uint32_t pio_sm_get_blocking(PIO pio, uint sm);

// hardware/pio_instructions.h
enum pio_src_dest { pio_pins = 0u, pio_x = 1u, pio_y = 2u, pio_isr = 6u, pio_osr = 7u };
uint pio_encode_set(enum pio_src_dest dest, uint value);
uint pio_encode_in(enum pio_src_dest src, uint count);
uint pio_encode_mov(enum pio_src_dest dest, enum pio_src_dest src);
void pio_sm_exec(PIO pio, uint sm, uint instr);
