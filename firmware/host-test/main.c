// vein-sim: runs a Blood program built for vein-runner on a simulated board.
//
//   vein-sim [--at MS:PIN=LEVEL]... [--stop-after MS] [--bme280] [--ssd1306] [--ds3231] [--lcd]
//            [--c-stack BYTES] [--memory BYTES] PROGRAM.wasm
//   vein-sim --pty [options]       behaves like vein-runner on a serial port: prints "PTY <path>",
//                                  takes a program over it, runs it in real time with its log
//                                  on the port, and takes the next upload while it runs
//            [--uploads N]         with --pty: exit once the Nth program has run
//            [--lose-byte N]       lose the Nth byte that arrives, once, as a bad cable would
//            [--tight]             take uploads in pieces, as a board without the RAM for them does
//   vein-sim --tcp PORT [options]  the same over the network, as vein-runner on Wi-Fi
//   devices: --pulse PIN=US, --dht, --ds18b20 PIN[=CENTI], --connect-to HOST:PORT, --offline,
//            --woke (the board says it woke from deep sleep)
#define _DEFAULT_SOURCE  // cfmakeraw, usleep
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "sim_board.h"
#include "vein_host.h"
#include "vein_proto.h"

typedef struct {
    const uint8_t* wasm;
    size_t len;
    vein_run_result result;
} job_t;

static void* run_job(void* p) {
    job_t* job = p;
    vein_host_run(job->wasm, job->len, &job->result);
    return NULL;
}

static uint8_t* read_file(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { perror(path); exit(2); }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

// --tight: no room for a whole upload, so it is kept piece by piece, as a board short of RAM writes
// it straight to flash.
static int tight;
static uint8_t* pieces;
static uint32_t pieces_len;

static uint8_t* pty_alloc_tight(void* ctx, uint32_t size) {
    (void)ctx, (void)size;
    return NULL;
}

static int pieces_begin(void* ctx, uint32_t size) {
    (void)ctx;
    pieces = malloc(size);
    pieces_len = 0;
    return pieces ? 0 : -1;
}

static int pieces_keep(void* ctx, uint32_t at, const uint8_t* bytes, uint32_t len) {
    (void)ctx;
    if (at != pieces_len || at % VP_CHUNK != 0) return -1;
    memcpy(pieces + at, bytes, len);
    pieces_len += len;
    return 0;
}

static long lose_byte;  // --lose-byte: which byte to lose, 0 for none
static long bytes_in;

// A byte, -1 on timeout, -2 when the other side has gone (a network uploader that finished).
static int pty_read(void* ctx, uint32_t timeout_ms) {
    int fd = *(int*)ctx;
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, (int)timeout_ms) <= 0) return -1;
    uint8_t b;
    ssize_t n = read(fd, &b, 1);
    if (n == 1 && ++bytes_in == lose_byte) return pty_read(ctx, timeout_ms);
    return n == 1 ? b : -2;
}

static int serve_tcp_port;

static void pty_write(void* ctx, const uint8_t* bytes, size_t len) {
    int fd = *(int*)ctx;
    while (len > 0) {
        ssize_t n = write(fd, bytes, len);
        if (n <= 0) return;
        bytes += n;
        len -= (size_t)n;
    }
}

static uint8_t* last_alloc;
static uint8_t* pty_alloc(void* ctx, uint32_t size) {
    (void)ctx;
    free(last_alloc);
    last_alloc = malloc(size);
    return last_alloc;
}

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// Listens on 127.0.0.1:port and waits for the uploader to connect.
static int accept_tcp(int port) {
    static int listener = -1;
    if (listener < 0) {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listener, (struct sockaddr*)&a, sizeof a) || listen(listener, 4)) { perror("listen"); exit(2); }
        printf("TCP 127.0.0.1:%d\n", port);
        fflush(stdout);
    }
    int fd = accept(listener, NULL, NULL);
    if (fd < 0) { perror("accept"); exit(2); }
    return fd;
}

static int open_pty(void) {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master)) { perror("pty"); exit(2); }
    struct termios t;
    tcgetattr(master, &t);
    cfmakeraw(&t);
    tcsetattr(master, TCSANOW, &t);
    printf("PTY %s\n", ptsname(master));
    fflush(stdout);
    return master;
}

// Waits for "VEIN" unless the running program already saw it, then takes the upload. Wi-Fi
// settings ("VEIW") on the way are taken and printed, as the board would store them.
static uint8_t* receive_over_pty(int* master_fd, size_t* len) {
    int kind = sim_upload_waiting();
    for (;;) {
        if (kind == VP_WIFI) {
            vp_io wio = {master_fd, pty_read, pty_write, pty_alloc, NULL, NULL};
            char ssid[64], pass[96];
            const char* werr = NULL;
            if (vp_receive_wifi(&wio, ssid, sizeof ssid, pass, sizeof pass, &werr) == 0) {
                printf("wifi: %s (%zu-character password)\n", ssid, strlen(pass));
                fflush(stdout);
                const char line[] = "vein: wifi: connected, 127.0.0.1 (simulated)\n";
                pty_write(master_fd, (const uint8_t*)line, sizeof line - 1);
            }
            kind = 0;
        }
        if (kind == VP_UPLOAD) break;
        vp_magic m = {0};
        int waited_ms = 0;
        while (!kind) {
            int b = pty_read(master_fd, 100);
            if (b == -2 && serve_tcp_port) {  // that uploader is done; wait for the next one
                close(*master_fd);
                *master_fd = accept_tcp(serve_tcp_port);
                sim_use_pty(*master_fd);
                continue;
            }
            if (b == -2) usleep(100000);  // nobody has the port open; wait as a board would
            if (b < 0) {
                waited_ms += 100;
                if (waited_ms >= 120000) { fprintf(stderr, "no upload within 120 s\n"); exit(3); }
                continue;
            }
            kind = vp_magic_feed(&m, (uint8_t)b);
        }
    }
    int master = *master_fd;
    sim_upload_clear();
    vp_io io = {&master, pty_read, pty_write, tight ? pty_alloc_tight : pty_alloc, pieces_begin, pieces_keep};
    uint8_t* prog = NULL;
    uint32_t n = 0;
    const char* err = NULL;
    if (vp_receive(&io, 512 * 1024, &prog, &n, &err)) {
        fprintf(stderr, "upload failed: %s\n", err);
        return NULL;
    }
    if (!prog) prog = pieces;
    printf("received %u bytes%s\n", n, tight ? " in pieces" : "");
    fflush(stdout);
    *len = n;
    return prog;
}

int main(int argc, char** argv) {
    const char* path = NULL;
    size_t c_stack = 0;
    int use_pty = 0;
    int tcp_port = 0;
    int uploads = 0;
    for (int i = 1; i < argc; i++) {
        unsigned ms, pin;
        int level;
        if (!strcmp(argv[i], "--at") && i + 1 < argc && sscanf(argv[i + 1], "%u:%u=%d", &ms, &pin, &level) == 3) {
            sim_schedule(pin, level, (uint64_t)ms * 1000);
            i++;
        } else if (!strcmp(argv[i], "--stop-after") && i + 1 < argc) {
            sim_stop_at(strtoull(argv[++i], NULL, 10) * 1000);
        } else if (!strcmp(argv[i], "--memory") && i + 1 < argc) {
            // as a board short of RAM gives a program less than its 64 KB page
            vein_host_set_memory_limit((uint32_t)strtoul(argv[++i], NULL, 10));
        } else if (!strcmp(argv[i], "--c-stack") && i + 1 < argc) {
            c_stack = strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--bme280")) {
            sim_enable_bme280();
        } else if (!strcmp(argv[i], "--ssd1306")) {
            sim_enable_ssd1306();
        } else if (!strcmp(argv[i], "--ds3231")) {
            sim_enable_ds3231();
        } else if (!strcmp(argv[i], "--lcd")) {
            sim_enable_lcd();
        } else if (!strcmp(argv[i], "--pty")) {
            use_pty = 1;
        } else if (!strcmp(argv[i], "--lose-byte") && i + 1 < argc) {
            lose_byte = strtol(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--tight")) {
            tight = 1;
        } else if (!strcmp(argv[i], "--uploads") && i + 1 < argc) {
            uploads = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--tcp") && i + 1 < argc) {
            tcp_port = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--pulse") && i + 1 < argc && sscanf(argv[i + 1], "%u=%u", &pin, &ms) == 2) {
            sim_set_pulse(pin, ms);
            i++;
        } else if (!strcmp(argv[i], "--dht")) {
            sim_enable_dht();
        } else if (!strcmp(argv[i], "--ds18b20") && i + 1 < argc) {
            int centi = 2500;
            int dpin = 0;
            if (sscanf(argv[i + 1], "%d=%d", &dpin, &centi) < 1) dpin = atoi(argv[i + 1]);
            sim_enable_ds18b20(dpin, centi);
            i++;
        } else if (!strcmp(argv[i], "--connect-to") && i + 1 < argc) {
            sim_connect_to(argv[++i]);
        } else if (!strcmp(argv[i], "--offline")) {
            sim_offline();
        } else if (!strcmp(argv[i], "--woke")) {
            sim_woke();
        } else {
            path = argv[i];
        }
    }
    job_t job = {0};
    if (use_pty || tcp_port) {
        signal(SIGPIPE, SIG_IGN);
        serve_tcp_port = use_pty ? 0 : tcp_port;
        int master = use_pty ? open_pty() : accept_tcp(tcp_port);
        sim_use_pty(master);
        sim_realtime(1);
        for (int n = 1;; n++) {
            uint8_t* prog = NULL;
            while (!(prog = receive_over_pty(&master, &job.len))) {}
            job.wasm = prog;
            vein_host_run(job.wasm, job.len, &job.result);
            printf("result: %s\n", job.result.message);
            fflush(stdout);
            if (uploads > 0 && n >= uploads) break;
        }
        usleep(300 * 1000);  // let the uploader read the last lines before the pty goes away
        return job.result.status == VEIN_RUN_BAD_MODULE || job.result.status == VEIN_RUN_TRAP;
    } else if (path) {
        job.wasm = read_file(path, &job.len);
    } else {
        fprintf(stderr, "usage: vein-sim [options] PROGRAM.wasm | vein-sim --pty [options]\n");
        return 2;
    }
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    // Runs on a painted stack of its own, to report how much C stack the run needed.
    size_t stack_size = c_stack ? (c_stack < 16384 ? 16384 : c_stack) : 1024 * 1024;
    uint8_t* stack = mmap(NULL, stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memset(stack, 0xA5, stack_size);
    pthread_attr_setstack(&attr, stack, stack_size);
    vein_host_set_stack(stack);  // as the runner does, so wasm3 traps before overflowing it
    pthread_create(&th, &attr, run_job, &job);
    pthread_join(th, NULL);
    size_t untouched = 0;
    while (untouched < stack_size && stack[untouched] == 0xA5) untouched++;
    printf("C stack used: %zu bytes\n", stack_size - untouched);
    printf("result: %s\n", job.result.message);
    if (sim_oled_bytes()) printf("display: %lu bytes sent\n", sim_oled_bytes());
    printf("static memory: %u bytes\n", vein_host_static_memory(job.wasm, job.len));
    printf("heap peak: %zu bytes, program memory %u bytes\n", sim_heap_peak(), job.result.memory_bytes);
    return job.result.status == VEIN_RUN_RETURNED || job.result.status == VEIN_RUN_STOPPED ? 0 : 1;
}
