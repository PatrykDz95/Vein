#include <string.h>

#include "vein_improv.h"

#define HEADER 7
static const uint8_t header[HEADER] = {'I', 'M', 'P', 'R', 'O', 'V', 1};

#define TYPE_STATE 1
#define TYPE_ERROR 2
#define TYPE_COMMAND 3
#define TYPE_RESULT 4

int vi_inside(const vi_reader* r) { return r->at >= HEADER; }

void vi_forget(vi_reader* r) { r->at = 0; }

// A string after its length, from data[*at], for one of `cap` bytes. 0 if there is none.
static int take(const vi_reader* r, uint8_t* at, char* out, size_t cap) {
    if (*at >= r->length) return 0;
    uint8_t n = r->data[(*at)++];
    if (n >= cap || n > r->length - *at) return 0;
    memcpy(out, r->data + *at, n);
    out[n] = 0;
    *at = (uint8_t)(*at + n);
    return 1;
}

static int understand(vi_reader* r) {
    r->error = VI_BAD_PACKET;
    if (r->length < 2 || r->data[1] != r->length - 2) return VI_OTHER;
    if (r->data[0] == VI_CONNECT) {
        uint8_t at = 2;
        if (!take(r, &at, r->ssid, sizeof r->ssid) || !take(r, &at, r->password, sizeof r->password) || r->ssid[0] == 0) return VI_OTHER;
        return VI_CONNECT;
    }
    if (r->data[0] >= VI_STATE && r->data[0] <= VI_NETWORKS) return r->data[0];
    r->error = VI_UNKNOWN;
    return VI_OTHER;
}

int vi_feed(vi_reader* r, uint8_t byte) {
    uint8_t at = r->at;
    if (at < HEADER) {
        if (byte == header[at]) {
            r->sum = at == 0 ? byte : (uint8_t)(r->sum + byte);
            r->at++;
        } else {
            r->sum = byte;
            r->at = byte == header[0] ? 1 : 0;
        }
        return 0;
    }
    if (at == HEADER) {
        r->sum = (uint8_t)(r->sum + byte);
        r->at = byte == TYPE_COMMAND ? HEADER + 1 : 0;  // the others only boards send
        return 0;
    }
    if (at == HEADER + 1) {
        r->sum = (uint8_t)(r->sum + byte);
        r->length = byte;
        r->at = byte <= sizeof r->data ? HEADER + 2 : 0;
        return 0;
    }
    uint8_t got = (uint8_t)(at - (HEADER + 2));
    if (got < r->length) {
        r->sum = (uint8_t)(r->sum + byte);
        r->data[got] = byte;
        r->at++;
        return 0;
    }
    r->at = 0;
    if (byte == r->sum) return understand(r);
    r->error = VI_BAD_PACKET;
    return VI_OTHER;
}

static void packet(vi_write write, void* ctx, uint8_t type, const uint8_t* data, uint8_t length) {
    uint8_t out[1 + HEADER + 2 + 255 + 2];
    size_t n = 0;
    out[n++] = '\n';  // whatever the program was printing ends here
    memcpy(out + n, header, HEADER);
    n += HEADER;
    out[n++] = type;
    out[n++] = length;
    memcpy(out + n, data, length);
    n += length;
    uint8_t sum = 0;
    for (size_t i = 1; i < n; i++) sum = (uint8_t)(sum + out[i]);
    out[n++] = sum;
    out[n++] = '\n';
    write(ctx, out, n);
}

void vi_state(vi_write write, void* ctx, uint8_t state) { packet(write, ctx, TYPE_STATE, &state, 1); }

void vi_error(vi_write write, void* ctx, uint8_t error) { packet(write, ctx, TYPE_ERROR, &error, 1); }

void vi_result(vi_write write, void* ctx, uint8_t command, const char* const* strings, int count) {
    uint8_t data[255];
    size_t n = 2;
    for (int i = 0; i < count; i++) {
        size_t len = strlen(strings[i]);
        if (len > 255 || n + 1 + len > sizeof data) continue;
        data[n++] = (uint8_t)len;
        memcpy(data + n, strings[i], len);
        n += len;
    }
    data[0] = command;
    data[1] = (uint8_t)(n - 2);
    packet(write, ctx, TYPE_RESULT, data, (uint8_t)n);
}
