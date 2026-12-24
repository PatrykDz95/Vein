// Uploading a program over the serial console, without reflashing the firmware.
//
// Host -> board: "VEIN", version (1 byte), size (u32 little-endian), CRC-32 (u32 LE).
// Board -> host: "READY\n", or "ERR <reason>\n".
// Host -> board: the program in chunks of VP_CHUNK bytes; the board answers each with ".".
// Board -> host: "OK <size>\n" once the CRC matches, or "ERR crc\n".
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

// Feeds one console byte; returns 1 when it completes "VEIN".
int vp_magic_feed(vp_magic* m, uint8_t byte);

typedef struct {
    void* ctx;
    // A byte within timeout_ms, or -1.
    int (*read_byte)(void* ctx, uint32_t timeout_ms);
    void (*write)(void* ctx, const uint8_t* bytes, size_t len);
    // Room for the program, or NULL.
    uint8_t* (*alloc)(void* ctx, uint32_t size);
} vp_io;

// After vp_magic_feed returned 1: receives the rest. Returns 0 and the program in *out, *out_len,
// or -1 with *err set (the host was told why).
int vp_receive(const vp_io* io, uint32_t max_size, uint8_t** out, uint32_t* out_len, const char** err);

uint32_t vp_crc32(uint32_t crc, const uint8_t* bytes, size_t len);

#ifdef __cplusplus
}
#endif

#endif
