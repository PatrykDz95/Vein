#include <stdio.h>
#include <string.h>

#include "vein_proto.h"

static const char MAGIC[4] = {'V', 'E', 'I', 'N'};

int vp_magic_feed(vp_magic* m, uint8_t byte) {
    if (m->matched == 3 && (byte == 'N' || byte == 'W')) {
        m->matched = 0;
        return byte == 'N' ? VP_UPLOAD : VP_WIFI;
    }
    if (m->matched < 3 && byte == (uint8_t)MAGIC[m->matched]) {
        m->matched++;
        return 0;
    }
    m->matched = byte == (uint8_t)MAGIC[0] ? 1 : 0;
    return 0;
}

uint32_t vp_crc32(uint32_t crc, const uint8_t* bytes, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= bytes[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void say(const vp_io* io, const char* text) {
    io->write(io->ctx, (const uint8_t*)text, strlen(text));
}

static int read_u32(const vp_io* io, uint32_t* out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int b = io->read_byte(io->ctx, 1000);
        if (b < 0) return -1;
        v |= (uint32_t)(uint8_t)b << (8 * i);
    }
    *out = v;
    return 0;
}

static int read_field(const vp_io* io, char* out, size_t cap) {
    int n = io->read_byte(io->ctx, 1000);
    if (n < 0 || (size_t)n >= cap) return -1;
    for (int i = 0; i < n; i++) {
        int b = io->read_byte(io->ctx, 1000);
        if (b < 0) return -1;
        out[i] = (char)b;
    }
    out[n] = 0;
    return 0;
}

int vp_receive_wifi(const vp_io* io, char* ssid, size_t ssid_cap, char* pass, size_t pass_cap, const char** err) {
    if (read_field(io, ssid, ssid_cap) || read_field(io, pass, pass_cap) || ssid[0] == 0) {
        *err = "bad Wi-Fi settings";
        say(io, "ERR wifi\n");
        return -1;
    }
    say(io, "OK wifi\n");
    return 0;
}

int vp_receive(const vp_io* io, uint32_t max_size, uint8_t** out, uint32_t* out_len, const char** err) {
    int version = io->read_byte(io->ctx, 1000);
    uint32_t size = 0, crc = 0;
    if (version < 0 || read_u32(io, &size) || read_u32(io, &crc)) {
        *err = "header timed out";
        say(io, "ERR header\n");
        return -1;
    }
    if (version != VP_VERSION) {
        *err = "unknown protocol version";
        say(io, "ERR version\n");
        return -1;
    }
    if (size < 8 || size > max_size) {
        char line[48];
        snprintf(line, sizeof line, "ERR size %lu\n", (unsigned long)max_size);
        *err = "program too large";
        say(io, line);
        return -1;
    }
    uint8_t* buf = io->alloc(io->ctx, size);
    if (!buf && (!io->begin || io->begin(io->ctx, size) != 0)) {
        *err = "out of memory";
        say(io, "ERR memory\n");
        return -1;
    }
    // The uploader repeats the header until it hears READY, so a board that was busy finds copies of
    // it here. The program comes only after READY: drop what is there.
    while (io->read_byte(io->ctx, 0) >= 0) {
    }
    say(io, "READY\n");
    uint32_t got = 0, sum = 0;
    while (got < size) {
        uint8_t piece[VP_CHUNK];
        uint32_t chunk_at = got;
        uint32_t chunk_end = got + VP_CHUNK < size ? got + VP_CHUNK : size;
        while (got < chunk_end) {
            int b = io->read_byte(io->ctx, 2000);
            if (b < 0) {
                *err = "upload timed out";
                say(io, "ERR timeout\n");
                return -1;
            }
            piece[got++ - chunk_at] = (uint8_t)b;
        }
        sum = vp_crc32(sum, piece, got - chunk_at);
        if (buf) {
            memcpy(buf + chunk_at, piece, got - chunk_at);
        } else if (io->keep(io->ctx, chunk_at, piece, got - chunk_at) != 0) {
            *err = "could not write to flash";
            say(io, "ERR flash\n");
            return -1;
        }
        // Only now: nothing arrives while the flash is being written.
        say(io, ".");
    }
    if (sum != crc) {
        *err = "CRC mismatch";
        say(io, "ERR crc\n");
        return -1;
    }
    char line[32];
    snprintf(line, sizeof line, "OK %lu\n", (unsigned long)size);
    say(io, line);
    *out = buf;
    *out_len = size;
    return 0;
}
