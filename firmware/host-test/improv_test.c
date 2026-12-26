// Wi-Fi setup from a browser, tried on a computer: ../vein-runner/src/vein_improv.c against packets as
// the Improv serial SDK makes them, damaged ones and noise.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vein_improv.h"

#define CHECK(what) do { if (!(what)) { fprintf(stderr, "improv_test.c:%d: %s\n", __LINE__, #what); exit(1); } } while (0)

static uint8_t sent[1024];
static size_t sent_len;
static void keep(void* ctx, const uint8_t* bytes, size_t len) {
    (void)ctx;
    CHECK(sent_len + len <= sizeof sent);
    memcpy(sent + sent_len, bytes, len);
    sent_len += len;
}

static size_t packet(uint8_t* out, uint8_t type, const uint8_t* data, uint8_t len) {
    memcpy(out, "IMPROV\1", 7);
    out[7] = type;
    out[8] = len;
    memcpy(out + 9, data, len);
    uint8_t sum = 0;
    for (int i = 0; i < 9 + len; i++) sum = (uint8_t)(sum + out[i]);
    out[9 + len] = sum;
    return 10u + len;
}

// What feeding all of it comes to, and that nothing comes of it earlier.
static int feed(vi_reader* r, const uint8_t* bytes, size_t len) {
    int last = 0;
    for (size_t i = 0; i < len; i++) {
        CHECK(last == 0);
        last = vi_feed(r, bytes[i]);
    }
    return last;
}

static int ask(vi_reader* r, uint8_t command, const char* data, uint8_t len) {
    uint8_t body[257], out[300];
    body[0] = command;
    body[1] = len;
    memcpy(body + 2, data, len);
    return feed(r, out, packet(out, 3, body, (uint8_t)(len + 2)));
}

int main(void) {
    vi_reader r;
    memset(&r, 0, sizeof r);

    // The browser asks for the state, among other things on the line.
    CHECK(feed(&r, (const uint8_t*)"IMPVEIN\nIMPROIMPROV", 19) == 0);
    memset(&r, 0, sizeof r);
    CHECK(ask(&r, VI_STATE, "", 0) == VI_STATE);
    CHECK(!vi_inside(&r));
    CHECK(ask(&r, VI_INFO, "", 0) == VI_INFO);
    CHECK(ask(&r, VI_NETWORKS, "", 0) == VI_NETWORKS);

    // A network with the uploader's magic in its name, an open one, and the longest there are.
    CHECK(ask(&r, VI_CONNECT, "\7VEINnet\4a b\"", 13) == VI_CONNECT);
    CHECK(strcmp(r.ssid, "VEINnet") == 0 && strcmp(r.password, "a b\"") == 0);
    CHECK(ask(&r, VI_CONNECT, "\3abc\0", 5) == VI_CONNECT);
    CHECK(strcmp(r.ssid, "abc") == 0 && r.password[0] == 0);
    char longest[98];
    memset(longest, 'x', sizeof longest);
    longest[0] = 32;
    longest[33] = 64;
    CHECK(ask(&r, VI_CONNECT, longest, 98) == VI_CONNECT);
    CHECK(strlen(r.ssid) == 32 && strlen(r.password) == 64);

    // Lengths that lie, a name that is too long or missing, and commands from the future.
    CHECK(ask(&r, VI_CONNECT, "\7VEIN", 5) == VI_OTHER && r.error == VI_BAD_PACKET);
    CHECK(ask(&r, VI_CONNECT, "\3abc", 4) == VI_OTHER && r.error == VI_BAD_PACKET);
    CHECK(ask(&r, VI_CONNECT, "\3abc\5abc", 8) == VI_OTHER && r.error == VI_BAD_PACKET);
    CHECK(ask(&r, VI_CONNECT, "\0\3abc", 5) == VI_OTHER && r.error == VI_BAD_PACKET);
    CHECK(ask(&r, VI_CONNECT, "", 0) == VI_OTHER && r.error == VI_BAD_PACKET);
    longest[0] = 33;
    CHECK(ask(&r, VI_CONNECT, longest, 98) == VI_OTHER && r.error == VI_BAD_PACKET);
    CHECK(ask(&r, 7, "", 0) == VI_OTHER && r.error == VI_UNKNOWN);
    uint8_t out[300];
    CHECK(feed(&r, out, packet(out, 3, (const uint8_t*)"\2\5", 2)) == VI_OTHER && r.error == VI_BAD_PACKET);

    // The start of a packet, and then something else.
    CHECK(feed(&r, (const uint8_t*)"IMPROV\1\3\120\1", 10) == 0 && vi_inside(&r));
    vi_forget(&r);
    CHECK(!vi_inside(&r) && ask(&r, VI_STATE, "", 0) == VI_STATE);

    // A flipped bit in any place is never taken for another request, and the next one is understood.
    size_t n = packet(out, 3, (const uint8_t*)"\1\10\3abc\3def", 10);
    for (size_t i = 0; i < n * 8; i++) {
        uint8_t bad[300];
        memcpy(bad, out, n);
        bad[i / 8] ^= (uint8_t)(1u << (i % 8));
        int got = 0;
        for (size_t k = 0; k < n; k++) {
            got = vi_feed(&r, bad[k]);
            CHECK(got == 0 || got == VI_OTHER);
        }
        for (int k = 0; k < 300 && vi_inside(&r); k++) vi_feed(&r, 0);
        CHECK(ask(&r, VI_STATE, "", 0) == VI_STATE);
    }

    // Answers: a line of their own, whole, with the sum right; what is too long is left out.
    char big[250];
    memset(big, 'y', sizeof big - 1);
    big[sizeof big - 1] = 0;
    const char* const strings[] = {"vein-runner", big, "", "ESP32"};
    vi_result(keep, 0, VI_INFO, strings, 4);
    CHECK(sent[0] == '\n' && sent[sent_len - 1] == '\n');
    static const uint8_t want[] = "IMPROV\1\4\25\3\23\13vein-runner\0\5ESP32";
    CHECK(sent_len == 1 + sizeof want - 1 + 1 + 1 && memcmp(sent + 1, want, sizeof want - 1) == 0);
    uint8_t sum = 0;
    for (size_t i = 1; i < sent_len - 2; i++) sum = (uint8_t)(sum + sent[i]);
    CHECK(sum == sent[sent_len - 2]);
    sent_len = 0;
    vi_state(keep, 0, VI_CONNECTED);
    CHECK(sent_len == 13 && memcmp(sent, "\nIMPROV\1\1\1\4", 11) == 0);

    // Noise.
    srand(1);
    for (long i = 0; i < 3000000; i++) {
        uint8_t byte = (uint8_t)rand();
        if (rand() % 4 != 0) byte = (uint8_t)"IMPROV\1\3\2\1VEIN"[rand() % 14];
        vi_feed(&r, byte);
        CHECK(r.at <= 9 + sizeof r.data);
    }
    puts("improv: ok");
    return 0;
}
