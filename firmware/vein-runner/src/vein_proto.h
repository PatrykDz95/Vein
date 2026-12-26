// Uploading a program over the serial console, without reflashing the firmware.
//
// Host -> board: "VEIN", version (1 byte), size (u32 little-endian), CRC-32 (u32 LE).
// Board -> host: "READY\n", or "ERR <reason>\n".
// Host -> board: the program in chunks of VP_CHUNK bytes; the board answers each with ".".
// Board -> host: "OK <size>\n" once the CRC matches, or "ERR crc\n".
//
// Wi-Fi setup: "VEIW", SSID length (1 byte), SSID, password length (1 byte), password.
// Board -> host: "OK wifi\n", then the board connects and prints its address.
#ifndef VEIN_PROTO_H
#define VEIN_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VP_VERSION 1
#define VP_CHUNK 256

typedef struct {
    uint8_t matched;
} vp_magic;

#define VP_UPLOAD 1
#define VP_WIFI 2
#define VP_IMPROV 3  // not found by vp_magic_feed: Wi-Fi setup from a browser, see vein_improv.h

// Feeds one console byte; returns VP_UPLOAD when it completes "VEIN", VP_WIFI for "VEIW".
int vp_magic_feed(vp_magic* m, uint8_t byte);

typedef struct {
    void* ctx;
    // A byte within timeout_ms, or -1.
    int (*read_byte)(void* ctx, uint32_t timeout_ms);
    void (*write)(void* ctx, const uint8_t* bytes, size_t len);
    // Room for the program, or NULL.
    uint8_t* (*alloc)(void* ctx, uint32_t size);
    // Where alloc has no room, the program is kept piece by piece instead: `begin` gets ready for
    // `size` bytes, `keep` takes at most VP_CHUNK of them, in order. Not 0 when that fails. Both may
    // be NULL.
    int (*begin)(void* ctx, uint32_t size);
    int (*keep)(void* ctx, uint32_t at, const uint8_t* bytes, uint32_t len);
} vp_io;

// After vp_magic_feed returned 1: receives the rest. Returns 0 and the program in *out, *out_len,
// or -1 with *err set (the host was told why). *out is NULL if the program went to `keep`; its CRC
// was right.
int vp_receive(const vp_io* io, uint32_t max_size, uint8_t** out, uint32_t* out_len, const char** err);

// After vp_magic_feed returned VP_WIFI: reads the SSID and password as C strings. 0, or -1.
int vp_receive_wifi(const vp_io* io, char* ssid, size_t ssid_cap, char* pass, size_t pass_cap, const char** err);

uint32_t vp_crc32(uint32_t crc, const uint8_t* bytes, size_t len);

#ifdef __cplusplus
}
#endif

#endif
