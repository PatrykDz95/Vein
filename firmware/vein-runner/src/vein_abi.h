// The contract between a Blood program built for a board and the vein-runner firmware.
//
// The program imports these functions from module "env" (Vein's `vein.BoardSys`) and exports
// `vein_main() -> i32`, which the firmware calls once after `__wasm_call_ctors`. Slices travel as
// a pointer into the program's memory and a length. Signatures use wasm3's notation:
// i = i32, I = i64, * = pointer (i32), v = no result.
#ifndef VEIN_ABI_H
#define VEIN_ABI_H

#define VEIN_ABI_VERSION 1

#define VEIN_IMPORTS(X)                                       \
    X(vein_board_pin_mode,      "i(ii)",      h_pin_mode)      \
    X(vein_board_digital_write, "i(ii)",      h_digital_write) \
    X(vein_board_digital_read,  "i(i)",       h_digital_read)  \
    X(vein_board_wait_edge,     "i(iii)",     h_wait_edge)     \
    X(vein_board_pwm,           "i(iii)",     h_pwm)           \
    X(vein_board_i2c,           "i(i*i*i)",   h_i2c)           \
    X(vein_board_spi,           "i(iii*i*i)", h_spi)           \
    X(vein_board_analog_read,   "i(i)",       h_analog_read)   \
    X(vein_board_analog_bits,   "i()",        h_analog_bits)   \
    X(vein_board_micros,        "I()",        h_micros)        \
    X(vein_board_sleep_us,      "v(I)",       h_sleep_us)      \
    X(vein_board_log,           "v(*i)",      h_log)           \
    X(vein_board_led_pin,       "i()",        h_led_pin)

#endif
