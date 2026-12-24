// vein-sim: runs a Blood program built for vein-runner on a simulated board.
//
//   vein-sim [--at MS:PIN=LEVEL]... [--stop-after MS] [--bme280] [--ssd1306]
//            [--c-stack BYTES] PROGRAM.wasm
//   vein-sim --pty [options]       behaves like vein-runner on a serial port: prints "PTY <path>",
//                                  takes a program over it, runs it in real time with its log
//                                  on the port, and takes the next upload while it runs
//            [--uploads N]         with --pty: exit once the Nth program has run
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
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

static int pty_read(void* ctx, uint32_t timeout_ms) {
    int fd = *(int*)ctx;
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, (int)timeout_ms) <= 0) return -1;
    uint8_t b;
    return read(fd, &b, 1) == 1 ? b : -1;
}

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

// Waits for "VEIN" unless the running program already saw it, then takes the upload.
static uint8_t* receive_over_pty(int master, size_t* len) {
    if (!sim_upload_waiting()) {
        vp_magic m = {0};
        for (;;) {
            int b = pty_read(&master, 120000);
            if (b < 0) { fprintf(stderr, "no upload within 120 s\n"); exit(3); }
            if (vp_magic_feed(&m, (uint8_t)b)) break;
        }
    }
    sim_upload_clear();
    vp_io io = {&master, pty_read, pty_write, pty_alloc};
    uint8_t* prog = NULL;
    uint32_t n = 0;
    const char* err = NULL;
    if (vp_receive(&io, 512 * 1024, &prog, &n, &err)) {
        fprintf(stderr, "upload failed: %s\n", err);
        return NULL;
    }
    printf("received %u bytes\n", n);
    fflush(stdout);
    *len = n;
    return prog;
}

int main(int argc, char** argv) {
    const char* path = NULL;
    size_t c_stack = 0;
    int use_pty = 0;
    int uploads = 0;
    for (int i = 1; i < argc; i++) {
        unsigned ms, pin;
        int level;
        if (!strcmp(argv[i], "--at") && i + 1 < argc && sscanf(argv[i + 1], "%u:%u=%d", &ms, &pin, &level) == 3) {
            sim_schedule(pin, level, (uint64_t)ms * 1000);
            i++;
        } else if (!strcmp(argv[i], "--stop-after") && i + 1 < argc) {
            sim_stop_at(strtoull(argv[++i], NULL, 10) * 1000);
        } else if (!strcmp(argv[i], "--c-stack") && i + 1 < argc) {
            c_stack = strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--bme280")) {
            sim_enable_bme280();
        } else if (!strcmp(argv[i], "--ssd1306")) {
            sim_enable_ssd1306();
        } else if (!strcmp(argv[i], "--pty")) {
            use_pty = 1;
        } else if (!strcmp(argv[i], "--uploads") && i + 1 < argc) {
            uploads = atoi(argv[++i]);
        } else {
            path = argv[i];
        }
    }
    job_t job = {0};
    if (use_pty) {
        int master = open_pty();
        sim_use_pty(master);
        sim_realtime(1);
        for (int n = 1;; n++) {
            uint8_t* prog = NULL;
            while (!(prog = receive_over_pty(master, &job.len))) {}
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
    pthread_create(&th, &attr, run_job, &job);
    pthread_join(th, NULL);
    size_t untouched = 0;
    while (untouched < stack_size && stack[untouched] == 0xA5) untouched++;
    printf("C stack used: %zu bytes\n", stack_size - untouched);
    printf("result: %s\n", job.result.message);
    if (sim_oled_bytes()) printf("display: %lu bytes sent\n", sim_oled_bytes());
    printf("heap peak: %zu bytes, program memory %u bytes\n", sim_heap_peak(), job.result.memory_bytes);
    return job.result.status == VEIN_RUN_RETURNED || job.result.status == VEIN_RUN_STOPPED ? 0 : 1;
}
