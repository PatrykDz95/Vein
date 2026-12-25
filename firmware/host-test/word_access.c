// Checks that wasm3 reads and writes its code pages only in whole, aligned 32-bit words. A plain
// ESP32 keeps them in instruction RAM (wasm3/m3_code.c), which takes nothing else: a byte access
// there stops the board, and neither QEMU nor a PC would notice.
//
// Built into vein-sim with gcc's kernel address sanitizer, which calls these functions for every
// memory access instead of a runtime of its own (see run-tests.sh).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define PAGES 4096
static uintptr_t from[PAGES], to[PAGES];
static unsigned pages;
static unsigned long words, bad;

static void report(void) {
    fprintf(stderr, "code pages: %u, word accesses %lu, others %lu\n", pages, words, bad);
}

void* AllocCodePage(uint32_t size) {
    void* p = calloc(1, size);
    if (!p || pages == PAGES) return NULL;
    if (pages == 0) atexit(report);
    from[pages] = (uintptr_t)p;
    to[pages++] = (uintptr_t)p + size;
    return p;
}

static void seen(uintptr_t at, size_t size) {
    for (unsigned i = 0; i < pages; i++) {
        if (at + size <= from[i] || at >= to[i]) continue;
        if (at % 4 == 0 && size % 4 == 0) {
            words++;
        } else if (bad++ < 5) {
            fprintf(stderr, "code page access of %zu bytes at offset %zu\n", size, (size_t)(at - from[i]));
        }
        return;
    }
}

#define EACH(N)                                                       \
    void __asan_load##N##_noabort(uintptr_t at) { seen(at, N); }      \
    void __asan_store##N##_noabort(uintptr_t at) { seen(at, N); }
EACH(1)
EACH(2)
EACH(4)
EACH(8)
EACH(16)
void __asan_loadN_noabort(uintptr_t at, size_t size) { seen(at, size); }
void __asan_storeN_noabort(uintptr_t at, size_t size) { seen(at, size); }
void __asan_handle_no_return(void) {}
