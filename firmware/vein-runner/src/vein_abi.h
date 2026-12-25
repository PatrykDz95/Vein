// The contract between a Blood program built for a board and the vein-runner firmware.
//
// The program imports these functions from module "env" (Vein's `vein.BoardSys`) and exports
// `vein_main() -> i32`, which the firmware calls once after `__wasm_call_ctors`. Slices travel as
// a pointer into the program's memory and a length. Signatures use wasm3's notation:
// i = i32, I = i64, * = pointer (i32), v = no result.
#ifndef VEIN_ABI_H
#define VEIN_ABI_H

#define VEIN_ABI_VERSION 2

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
    X(vein_board_led_pin,       "i()",        h_led_pin)       \
    X(vein_board_pulse_in,      "I(iii)",     h_pulse_in)      \
    X(vein_board_dht,           "i(ii*i)",    h_dht)           \
    X(vein_board_ws2812,        "i(i*i)",     h_ws2812)        \
    X(vein_board_ow_reset,      "i(i)",       h_ow_reset)      \
    X(vein_board_ow_write,      "i(i*ii)",    h_ow_write)      \
    X(vein_board_ow_read,       "i(i*i)",     h_ow_read)       \
    X(vein_board_tcp_connect,   "i(*iii)",    h_tcp_connect)   \
    X(vein_board_tcp_send,      "i(i*i)",     h_tcp_send)      \
    X(vein_board_tcp_recv,      "i(i*ii)",    h_tcp_recv)      \
    X(vein_board_tcp_close,     "v(i)",       h_tcp_close)     \
    X(vein_board_net_status,    "i()",        h_net_status)    \
    X(vein_board_tls_connect,   "i(*iii*i)",  h_tls_connect)   \
    X(vein_board_deep_sleep,    "i(I)",       h_deep_sleep)    \
    X(vein_board_wake_reason,   "i()",        h_wake_reason)   \
    X(vein_board_encoder_open,  "i(ii)",      h_encoder_open)  \
    X(vein_board_encoder_count, "I(i)",       h_encoder_count)

// Negative results the program understands (Vein's Error): -1 nothing came, -2 no network,
// -3 unknown host, -4 connection closed, -38 not supported on this board. Other negatives are
// errno values: for a TLS connect, -22 no CA given, -24 no TLS slot free, -12 not enough memory,
// -62 no time from NTP to check certificates with, -71 the connection or its handshake failed;
// for an encoder counter, -16 every counter is taken, -22 pins it cannot use.
#define VEIN_NONE -1
#define VEIN_NO_NETWORK -2
#define VEIN_UNKNOWN_HOST -3
#define VEIN_CLOSED -4
#define VEIN_UNSUPPORTED -38

#endif
