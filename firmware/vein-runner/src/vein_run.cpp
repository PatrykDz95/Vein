// See vein_run.h.
#include "vein_run.h"

#include <Arduino.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(ESP32)
#include <esp_heap_caps.h>
#endif

namespace {
const uint8_t PAINT = 0xA5;

// How much C stack to give the next program.
uint32_t choose_stack() {
#if defined(ESP32)
    // The examples use 4-14 KB on an emulated ESP32 and 4-12 KB on an ESP32-C3
    // (firmware/emu-test). 40 KB leaves wasm3 a 10 KB margin below its limit for the board's own
    // functions, and the rest of the RAM to the program; with PSRAM there is enough for 64 KB.
    return (psramFound() ? 64u : 40u) * 1024u;
#elif defined(PICO_RP2350)
    return 64u * 1024u;  // 520 KB of RAM, and tail calls: the full 16 KB margin (vein_run.h)
#elif defined(ARDUINO_ARCH_RP2040)
    // No tail calls, but wasm3 bounces between operations, as on Xtensa; 264 KB in all.
    return 40u * 1024u;
#else
    return 0;
#endif
}

// Allocates the stack, making `size` smaller if that is what it takes to leave room for the
// program. An ESP32's RAM comes in separate regions, the largest free block about 107 KB on a
// plain one, and a program's WebAssembly memory needs 64 KB in one piece. A stack that just
// misses a smaller region lands in the largest one and leaves too little there; one a few KB
// smaller fits beside it.
uint8_t* alloc_stack(uint32_t& size) {
#if defined(ESP32)
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (psramFound()) {  // the program's memory goes to PSRAM: only the stack has to fit
        for (; size > 32u * 1024u; size -= 4u * 1024u) {
            uint8_t* stack = (uint8_t*)heap_caps_malloc(size, caps);
            if (stack != nullptr) return stack;
        }
        return (uint8_t*)heap_caps_malloc(size, caps);
    }
    const uint32_t page = 64u * 1024u + 1024u;  // and wasm3's header, and the heap's own
    for (uint32_t s = size; s >= 32u * 1024u; s -= 2u * 1024u) {
        uint8_t* stack = (uint8_t*)heap_caps_malloc(s, caps);
        if (stack != nullptr && heap_caps_get_largest_free_block(caps) >= page) {
            size = s;
            return stack;
        }
        free(stack);
    }
    // No room for a whole page anyway (Wi-Fi is on, say): the smallest stack, so the rest gets more.
    size = 32u * 1024u;
    return (uint8_t*)heap_caps_malloc(size, caps);
#else
    return (uint8_t*)malloc(size);
#endif
}

// How much of its 64 KB page to give the program, 0 for all of it: less where that would leave
// too little for the rest. wasm3 compiles the program into RAM as it runs, up to 2.4 times its
// size for the examples, and needs 28 KB more for its own; 16 KB stay free for Wi-Fi and TCP.
// The examples touch 21 KB at most, 16 KB of that their stack (tools/wasm-ld-mcu).
uint32_t choose_memory(uint32_t len) {
#if defined(ESP32)
    if (psramFound()) return 0;
    uint32_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#elif defined(ARDUINO_ARCH_RP2040)
    uint32_t free_now = rp2040.getFreeHeap();
    uint32_t largest = free_now;
#else
    uint32_t free_now = 0xFFFFFFFFu;
    uint32_t largest = free_now;
    (void)len;
#endif
    const uint32_t page = 64u * 1024u, least = 24u * 1024u;
    uint32_t rest = len * 12u / 5u + 44u * 1024u;
    uint32_t give = free_now > rest ? free_now - rest : 0;
    if (largest < give + 1024u) give = largest > 1024u ? largest - 1024u : 0;
    if (give >= page) return 0;
    if (give < least) give = least;
    return give & ~1023u;
}

uint32_t used_of(const uint8_t* stack, uint32_t size) {
    uint32_t untouched = 0;
    while (untouched < size && stack[untouched] == PAINT) untouched++;
    return size - untouched;
}

struct Job {
    const uint8_t* wasm;
    size_t len;
    vein_run_result* out;
#if defined(ESP32)
    TaskHandle_t waiter;
    volatile bool done;
#endif
};

void job_body(void* p) {
    Job* job = (Job*)p;
    vein_host_run(job->wasm, job->len, job->out);
}
}

#if defined(ESP32)
// ---- ESP32: a FreeRTOS task on the stack we allocated ----

static void job_task(void* p) {
    job_body(p);
    ((Job*)p)->done = true;
    xTaskNotifyGive(((Job*)p)->waiter);
    vTaskSuspend(nullptr);  // the caller deletes it; its stack is ours to free
}

static bool run_on(uint8_t* stack, uint32_t size, Job* job) {
    StaticTask_t* tcb = (StaticTask_t*)heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (tcb == nullptr) return false;
    job->waiter = xTaskGetCurrentTaskHandle();
    TaskHandle_t task = xTaskCreateStaticPinnedToCore(job_task, "vein", size, job, uxTaskPriorityGet(nullptr),
                                                      (StackType_t*)stack, tcb, xPortGetCoreID());
    if (task == nullptr) {
        free(tcb);
        return false;
    }
    // A notification from anything else must not end the wait early: the flag says it is done.
    while (!job->done) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    vTaskDelete(task);
    free(tcb);
    return true;
}

#elif defined(ARDUINO_ARCH_RP2040) && (defined(__arm__) || defined(__riscv))
// ---- RP2040 and RP2350: switch the stack pointer for the call ----

// vein_on_stack(arg, fn, top): calls fn(arg) with the stack pointer at top, then comes back on
// the stack it was called on. Interrupts that come meanwhile run on the new stack.
extern "C" void vein_on_stack(void* arg, void (*fn)(void*), void* top);

#if defined(__arm__)
// Thumb-1 instructions only, so the same code runs on the Cortex-M0+ and the Cortex-M33.
__asm__(
    "  .syntax unified\n"
    "  .text\n"
    "  .align 2\n"
    "  .global vein_on_stack\n"
    "  .thumb\n"
    "  .thumb_func\n"
    "  .type vein_on_stack, %function\n"
    "vein_on_stack:\n"
    "  mov r3, sp\n"
    "  mov sp, r2\n"
    "  push {r3, lr}\n"
    "  blx r1\n"
    "  pop {r2, r3}\n"
    "  mov sp, r2\n"
    "  bx r3\n"
    "  .size vein_on_stack, .-vein_on_stack\n");
#else
__asm__(
    "  .text\n"
    "  .align 2\n"
    "  .global vein_on_stack\n"
    "  .type vein_on_stack, @function\n"
    "vein_on_stack:\n"
    "  mv t0, sp\n"
    "  addi sp, a2, -16\n"
    "  sw t0, 0(sp)\n"
    "  sw ra, 4(sp)\n"
    "  jalr a1\n"
    "  lw t0, 0(sp)\n"
    "  lw ra, 4(sp)\n"
    "  mv sp, t0\n"
    "  ret\n"
    "  .size vein_on_stack, .-vein_on_stack\n");
#endif

static bool run_on(uint8_t* stack, uint32_t size, Job* job) {
    void* top = (void*)(((uintptr_t)stack + size) & ~(uintptr_t)15);
#if defined(__ARM_ARCH_8M_MAIN__) || defined(__ARM_ARCH_8_1M_MAIN__)
    // The Cortex-M33 faults when the stack pointer goes below MSPLIM: point it at the bottom of
    // the program's stack, so running past it stops the board instead of overwriting the heap.
    uint32_t limit;
    __asm__ volatile("mrs %0, msplim" : "=r"(limit));
    __asm__ volatile("msr msplim, %0" : : "r"((((uintptr_t)stack) + 64u) & ~(uintptr_t)7));
#endif
    vein_on_stack(job, job_body, top);
#if defined(__ARM_ARCH_8M_MAIN__) || defined(__ARM_ARCH_8_1M_MAIN__)
    __asm__ volatile("msr msplim, %0" : : "r"(limit));
#endif
    return true;
}

#else

static bool run_on(uint8_t*, uint32_t, Job*) { return false; }

#endif

void vein_run(const uint8_t* wasm, size_t len, vein_run_result* out, vein_stack_report* report) {
    report->size = 0;
    report->used = 0;
    report->memory_limit = 0;
    Job job = {};
    job.wasm = wasm;
    job.len = len;
    job.out = out;
    uint32_t size = choose_stack();
    uint8_t* stack = size ? alloc_stack(size) : nullptr;
    if (size && stack == nullptr) {
        memset(out, 0, sizeof *out);
        out->status = VEIN_RUN_TRAP;
        snprintf(out->message, sizeof out->message, "no memory for the program's C stack (%lu KB)",
                 (unsigned long)(size / 1024));
        return;
    }
    if (stack != nullptr) {
        memset(stack, PAINT, size);
        vein_host_set_stack(stack);
        report->memory_limit = choose_memory((uint32_t)len);
        vein_host_set_memory_limit(report->memory_limit);
        bool ran = run_on(stack, size, &job);
        vein_host_set_stack(nullptr);
        if (ran) {
            report->size = size;
            report->used = used_of(stack, size);
        } else {
            // Running on the caller's small stack instead would overflow it: say so.
            memset(out, 0, sizeof *out);
            out->status = VEIN_RUN_TRAP;
            snprintf(out->message, sizeof out->message, "could not start the program's task");
        }
        free(stack);
        return;
    }
    vein_host_run(wasm, len, out);
}
