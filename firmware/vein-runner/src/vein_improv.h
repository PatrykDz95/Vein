// Wi-Fi setup from a browser over the serial port: Improv Wi-Fi (https://www.improv-wifi.com/serial),
// which the installer page and other web tools speak. Plain C, tried on a computer
// (firmware/host-test); what it is asked to do is up to the caller.
//
// A packet, either way: "IMPROV", version 1, type, length, that many bytes, and the low byte of the
// sum of everything before.
#ifndef VEIN_IMPROV_H
#define VEIN_IMPROV_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// What a packet to the board can ask for.
#define VI_CONNECT 1    // `ssid` and `password`
#define VI_STATE 2
#define VI_INFO 3
#define VI_NETWORKS 4
#define VI_OTHER 255    // something this version does not know, or a packet that makes no sense: answer `error`

// What vi_state sends.
#define VI_READY 2
#define VI_CONNECTING 3
#define VI_CONNECTED 4

// What vi_error sends.
#define VI_NO_ERROR 0
#define VI_BAD_PACKET 1
#define VI_UNKNOWN 2
#define VI_NOT_CONNECTED 3

typedef struct vi_reader {
    uint8_t at;            // how much of a packet has come
    uint8_t sum;
    uint8_t length;
    uint8_t data[104];     // command, length, and at most a name of 32 bytes and a password of 64
    // After vi_feed returned VI_CONNECT, as C strings; after VI_OTHER, `error`.
    char ssid[33];
    char password[65];
    uint8_t error;
    uint32_t heard;        // the caller's: when it last fed a byte
} vi_reader;

// Feeds one byte; returns what is asked for when it completes a packet, else 0.
int vi_feed(vi_reader* r, uint8_t byte);

// Whether the bytes that come now belong to a packet, not to an upload.
int vi_inside(const vi_reader* r);

// Forgets the start of a packet whose rest is not coming, or it would take an upload for it.
void vi_forget(vi_reader* r);

// An answer goes out in one piece. `write` as in vein_proto.h.
typedef void (*vi_write)(void* ctx, const uint8_t* bytes, size_t len);
void vi_state(vi_write write, void* ctx, uint8_t state);
void vi_error(vi_write write, void* ctx, uint8_t error);
// The answer to `command`: `count` strings. Ones that do not fit into a packet are left out.
void vi_result(vi_write write, void* ctx, uint8_t command, const char* const* strings, int count);

#ifdef __cplusplus
}
#endif

#endif
