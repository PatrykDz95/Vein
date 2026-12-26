// The board's side of the ABI in vein_abi.h: each import checks the program's pointers, then
// calls the board (vein_board.h). Sleeping and waiting happen in 10 ms slices with vb_poll in
// between, so a new upload can stop a running program.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wasm3/wasm3.h"
#include "wasm3/m3_env.h"
#include "vein_abi.h"
#include "vein_board.h"
#include "vein_host.h"

static const char VEIN_TRAP_STOP[] = "vein: stopped for an upload";
static const char VEIN_TRAP_SLEEP[] = "vein: deep sleep";
static uint64_t slept_us;
#define VEIN_SLICE_US 10000u

// Sleeps us microseconds in slices; returns non-zero when vb_poll asks to stop.
static int host_sleep(uint64_t us) {
    while (us > 0) {
        uint64_t step = us < VEIN_SLICE_US ? us : VEIN_SLICE_US;
        vb_sleep_us(step);
        us -= step;
        if (vb_poll()) return 1;
    }
    return vb_poll();
}

static m3ApiRawFunction(h_pin_mode) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, mode)
    m3ApiReturn(vb_pin_mode(pin, mode));
}

static m3ApiRawFunction(h_digital_write) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, high)
    m3ApiReturn(vb_digital_write(pin, high));
}

static m3ApiRawFunction(h_digital_read) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiReturn(vb_digital_read(pin));
}

// Polls the pin about once a millisecond: 1 rising, 0 falling, -1 timeout.
static m3ApiRawFunction(h_wait_edge) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, edge)
    m3ApiGetArg(uint32_t, timeout_ms)
    int32_t was = vb_digital_read(pin);
    if (was < 0) m3ApiReturn(-1);
    uint64_t deadline = vb_micros() + (uint64_t)timeout_ms * 1000u;
    while (vb_micros() < deadline) {
        vb_sleep_us(1000);
        int32_t now = vb_digital_read(pin);
        if (now != was) {
            if ((now == 1 && edge != 1) || (now == 0 && edge != 0)) m3ApiReturn(now);
            was = now;
        }
        if (vb_poll()) m3ApiTrap(VEIN_TRAP_STOP);
    }
    m3ApiReturn(-1);
}

static m3ApiRawFunction(h_pwm) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, freq_hz)
    m3ApiGetArg(uint32_t, duty)
    m3ApiReturn(vb_pwm(pin, freq_hz, duty > 65535u ? 65535u : duty));
}

static m3ApiRawFunction(h_i2c) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, addr)
    m3ApiGetArgMem(const uint8_t*, tx)
    m3ApiGetArg(uint32_t, tx_len)
    m3ApiGetArgMem(uint8_t*, rx)
    m3ApiGetArg(uint32_t, rx_len)
    if (tx_len) m3ApiCheckMem(tx, tx_len);
    if (rx_len) m3ApiCheckMem(rx, rx_len);
    m3ApiReturn(vb_i2c(addr, tx, tx_len, rx, rx_len));
}

static m3ApiRawFunction(h_spi) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, cs)
    m3ApiGetArg(uint32_t, speed_hz)
    m3ApiGetArg(uint32_t, mode)
    m3ApiGetArgMem(const uint8_t*, tx)
    m3ApiGetArg(uint32_t, tx_len)
    m3ApiGetArgMem(uint8_t*, rx)
    m3ApiGetArg(uint32_t, rx_len)
    if (tx_len != rx_len) m3ApiReturn(22);
    if (tx_len) {
        m3ApiCheckMem(tx, tx_len);
        m3ApiCheckMem(rx, rx_len);
    }
    m3ApiReturn(vb_spi(cs, speed_hz, mode, tx, rx, tx_len));
}

static m3ApiRawFunction(h_analog_read) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiReturn(vb_analog_read(pin));
}

static m3ApiRawFunction(h_analog_bits) {
    m3ApiReturnType(int32_t)
    m3ApiReturn((int32_t)vb_analog_bits());
}

static m3ApiRawFunction(h_micros) {
    m3ApiReturnType(uint64_t)
    m3ApiReturn(vb_micros());
}

static m3ApiRawFunction(h_sleep_us) {
    m3ApiGetArg(uint64_t, us)
    if (host_sleep(us)) m3ApiTrap(VEIN_TRAP_STOP);
    m3ApiSuccess();
}

static m3ApiRawFunction(h_log) {
    m3ApiGetArgMem(const char*, text)
    m3ApiGetArg(uint32_t, len)
    if (len) m3ApiCheckMem(text, len);
    vb_log(text, len);
    if (vb_poll()) m3ApiTrap(VEIN_TRAP_STOP);
    m3ApiSuccess();
}

static m3ApiRawFunction(h_led_pin) {
    m3ApiReturnType(int32_t)
    m3ApiReturn(vb_led_pin());
}

static m3ApiRawFunction(h_pulse_in) {
    m3ApiReturnType(int64_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, level)
    m3ApiGetArg(uint32_t, timeout_us)
    int64_t us = vb_pulse_in(pin, level, timeout_us);
    if (vb_poll()) m3ApiTrap(VEIN_TRAP_STOP);
    m3ApiReturn(us);
}

static m3ApiRawFunction(h_dht) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArg(uint32_t, model)
    m3ApiGetArgMem(uint8_t*, frame)
    m3ApiGetArg(uint32_t, len)
    if (len < 5) m3ApiReturn(22);
    m3ApiCheckMem(frame, 5);
    m3ApiReturn(vb_dht(pin, model, frame));
}

static m3ApiRawFunction(h_ws2812) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArgMem(const uint8_t*, grb)
    m3ApiGetArg(uint32_t, len)
    if (len) m3ApiCheckMem(grb, len);
    m3ApiReturn(vb_ws2812(pin, grb, len));
}

static m3ApiRawFunction(h_ow_reset) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiReturn(vb_ow_reset(pin));
}

static m3ApiRawFunction(h_ow_write) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArgMem(const uint8_t*, bytes)
    m3ApiGetArg(uint32_t, len)
    m3ApiGetArg(uint32_t, power)
    if (len) m3ApiCheckMem(bytes, len);
    m3ApiReturn(vb_ow_write(pin, bytes, len, power));
}

static m3ApiRawFunction(h_ow_read) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, pin)
    m3ApiGetArgMem(uint8_t*, bytes)
    m3ApiGetArg(uint32_t, len)
    if (len) m3ApiCheckMem(bytes, len);
    m3ApiReturn(vb_ow_read(pin, bytes, len));
}

static m3ApiRawFunction(h_tcp_connect) {
    m3ApiReturnType(int32_t)
    m3ApiGetArgMem(const char*, host)
    m3ApiGetArg(uint32_t, host_len)
    m3ApiGetArg(uint32_t, port)
    m3ApiGetArg(uint32_t, timeout_ms)
    if (host_len == 0 || host_len > 253) m3ApiReturn(VEIN_UNKNOWN_HOST);
    m3ApiCheckMem(host, host_len);
    m3ApiReturn(vb_tcp_connect(host, host_len, port, timeout_ms));
}

// Whether `ca` holds a PEM certificate at all (a bundle may have comment lines around them).
static int has_pem_cert(const char* ca, uint32_t len) {
    static const char begin[] = "-----BEGIN CERTIFICATE-----";
    const uint32_t n = sizeof begin - 1;
    for (uint32_t i = 0; i + n <= len; i++) {
        if (memcmp(ca + i, begin, n) == 0) return 1;
    }
    return 0;
}

static m3ApiRawFunction(h_tls_connect) {
    m3ApiReturnType(int32_t)
    m3ApiGetArgMem(const char*, host)
    m3ApiGetArg(uint32_t, host_len)
    m3ApiGetArg(uint32_t, port)
    m3ApiGetArg(uint32_t, timeout_ms)
    m3ApiGetArgMem(const char*, ca)
    m3ApiGetArg(uint32_t, ca_len)
    if (host_len == 0 || host_len > 253) m3ApiReturn(VEIN_UNKNOWN_HOST);
    if (ca_len == 0 || ca_len > 16384) m3ApiReturn(-22);  // EINVAL: a CA (bundle) is required
    m3ApiCheckMem(host, host_len);
    m3ApiCheckMem(ca, ca_len);
    if (!has_pem_cert(ca, ca_len)) m3ApiReturn(-22);
    m3ApiReturn(vb_tls_connect(host, host_len, port, timeout_ms, ca, ca_len));
}

static m3ApiRawFunction(h_tcp_send) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, conn)
    m3ApiGetArgMem(const uint8_t*, bytes)
    m3ApiGetArg(uint32_t, len)
    if (len) m3ApiCheckMem(bytes, len);
    m3ApiReturn(vb_tcp_send(conn, bytes, len));
}

// Waits in 10 ms slices, checking for an upload between them.
static m3ApiRawFunction(h_tcp_recv) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, conn)
    m3ApiGetArgMem(uint8_t*, into)
    m3ApiGetArg(uint32_t, cap)
    m3ApiGetArg(uint32_t, timeout_ms)
    if (cap) m3ApiCheckMem(into, cap);
    uint64_t deadline = vb_micros() + (uint64_t)timeout_ms * 1000u;
    for (;;) {
        uint64_t now = vb_micros();
        uint32_t left_ms = now >= deadline ? 0 : (uint32_t)((deadline - now + 999) / 1000);
        int32_t n = vb_tcp_recv(conn, into, cap, left_ms < 10 ? left_ms : 10);
        if (n != 0) m3ApiReturn(n);
        if (vb_poll()) m3ApiTrap(VEIN_TRAP_STOP);
        if (vb_micros() >= deadline) m3ApiReturn(0);
    }
}

static m3ApiRawFunction(h_tcp_close) {
    m3ApiGetArg(uint32_t, conn)
    vb_tcp_close(conn);
    m3ApiSuccess();
}

static m3ApiRawFunction(h_net_status) {
    m3ApiReturnType(int32_t)
    m3ApiReturn(vb_net_status());
}

static m3ApiRawFunction(h_deep_sleep) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint64_t, us)
    int32_t r = vb_deep_sleep(us);
    if (r == 0) {
        slept_us = us;
        m3ApiTrap(VEIN_TRAP_SLEEP);  // a simulated board: the run ends here, as on a real one
    }
    m3ApiReturn(r);
}

static m3ApiRawFunction(h_wake_reason) {
    m3ApiReturnType(int32_t)
    m3ApiReturn(vb_wake_reason());
}

static m3ApiRawFunction(h_encoder_open) {
    m3ApiReturnType(int32_t)
    m3ApiGetArg(uint32_t, a)
    m3ApiGetArg(uint32_t, b)
    m3ApiReturn(vb_encoder_open(a, b));
}

static m3ApiRawFunction(h_encoder_count) {
    m3ApiReturnType(int64_t)
    m3ApiGetArg(uint32_t, handle)
    m3ApiReturn(vb_encoder_count(handle));
}

static void fail(vein_run_result* out, vein_run_status status, const char* what, const char* why) {
    out->status = status;
    snprintf(out->message, sizeof out->message, "%s: %s", what, why ? why : "?");
}

// Binds every import the module has; one it does not import is not an error. One this runner
// does not have is: a program built against a newer Vein would otherwise trap mid-run, the first
// time it called it. `missing` gets its name.
static M3Result link_imports(IM3Module module, const char** missing) {
    M3Result r;
#define VEIN_LINK(name, sig, fn)                                         \
    r = m3_LinkRawFunction(module, "env", #name, sig, &fn);              \
    if (r && r != m3Err_functionLookupFailed) return r;
    VEIN_IMPORTS(VEIN_LINK)
#undef VEIN_LINK
    for (u32 i = 0; i < module->numFuncImports; i++) {
        if (!module->functions[i].compiled) {
            *missing = module->functions[i].import.fieldUtf8;
            return m3Err_functionLookupFailed;
        }
    }
    return m3Err_none;
}

extern void* volatile m3_hostStackBase;  // wasm3/m3_host_none.h

void vein_host_set_stack(void* low_end) {
    m3_hostStackBase = low_end;
}

uint32_t vein_host_stack_left(void) {
    uintptr_t here = (uintptr_t)__builtin_frame_address(0), low = (uintptr_t)m3_hostStackBase;
    return low == 0 || here < low ? 0xFFFFFFFFu : (uint32_t)(here - low);
}

static uint32_t memory_limit;       // for the program that runs, or ran last
static uint32_t memory_limit_asked;

void vein_host_set_memory_limit(uint32_t bytes) {
    memory_limit_asked = bytes;
}
uint32_t vein_host_memory_limit(void) {
    return memory_limit;
}

// Takes the block the program's memory will go to before wasm3's own allocations nibble at it: after a
// program that used the network the free RAM can be in pieces, only one of them large enough. Settles
// for less, down to `least`, where even that one is too small by now.
static void* hold_memory(uint32_t least, size_t* size) {
    const uint32_t want = memory_limit ? memory_limit : 65536;
    for (uint32_t bytes = want; bytes >= least; bytes -= 1024) {
        *size = bytes + sizeof(M3MemoryHeader);
        void* block = m3_Malloc("Wasm Linear Memory", *size);
        if (!block) continue;
        if (bytes < want) memory_limit = bytes;
        return block;
    }
    return NULL;
}
void (*vein_host_before_free)(void);

// An unsigned LEB128 number at *at; moves *at past it, or to `end` if it does not fit there.
static uint32_t leb(const uint8_t** at, const uint8_t* end) {
    uint32_t v = 0;
    for (unsigned shift = 0; *at < end; shift += 7) {
        uint8_t b = *(*at)++;
        if (shift < 32) v |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) return v;
    }
    return 0;
}

uint32_t vein_host_static_memory(const uint8_t* wasm, size_t len) {
    const uint8_t *at = wasm + 8, *end = wasm + len;
    uint32_t last = 0;
    if (len < 8) return 0;
    while (at < end) {
        uint8_t id = *at++;
        uint32_t size = leb(&at, end);
        if (size > (size_t)(end - at)) return 0;
        if (id != 11) {  // the data section
            at += size;
            continue;
        }
        end = at + size;
        for (uint32_t n = leb(&at, end); n > 0 && at < end; n--) {
            uint32_t flags = leb(&at, end);
            uint32_t offset = 0;
            if (flags == 2) leb(&at, end);  // which memory
            if (flags != 1) {               // 1: a passive segment, which has no place
                if (at >= end || *at++ != 0x41) return last;  // i32.const, as wasm-ld writes them
                offset = leb(&at, end);  // signed, but the same for an offset, which is not negative
                if (at >= end || *at++ != 0x0B) return last;
            }
            uint32_t bytes = leb(&at, end);
            if (bytes > (size_t)(end - at)) return last;
            at += bytes;
            if (flags != 1 && offset + bytes > last) last = offset + bytes;
        }
        return last;
    }
    return last;
}

void vein_host_run(const uint8_t* wasm, size_t len, vein_run_result* out) {
    memset(out, 0, sizeof *out);
    memory_limit = memory_limit_asked;
    uint32_t least = vein_host_static_memory(wasm, len);
    if (least < 8192) least = 8192;
    size_t held_size = 0;
    void* held = hold_memory(least, &held_size);
    IM3Environment env = m3_NewEnvironment();
    if (!env) { fail(out, VEIN_RUN_BAD_MODULE, "wasm3", "out of memory"); m3_Free(held); return; }
    IM3Runtime runtime = m3_NewRuntime(env, VEIN_WASM3_STACK, NULL);
    if (!runtime) {
        fail(out, VEIN_RUN_BAD_MODULE, "wasm3", "out of memory");
        m3_FreeEnvironment(env);
        m3_Free(held);
        return;
    }
    runtime->memoryBlock = held;  // the runtime's from here on
    runtime->memoryBlockSize = held_size;
    runtime->memoryLimit = memory_limit;
    IM3Module module = NULL;
    M3Result r = m3_ParseModule(env, &module, wasm, (uint32_t)len);
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "parse", r); goto done; }
    r = m3_LoadModule(runtime, module);
    // The runtime owns the module even when loading it fails, so m3_FreeRuntime frees it.
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "load", r); goto done; }
    const char* missing = NULL;
    r = link_imports(module, &missing);
    if (r && missing) {
        out->status = VEIN_RUN_BAD_MODULE;
        snprintf(out->message, sizeof out->message, "needs %.40s, which this vein-runner lacks; reflash it", missing);
        goto done;
    }
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "link", r); goto done; }

    IM3Function ctors;
    if (m3_FindFunction(&ctors, runtime, "__wasm_call_ctors") == m3Err_none) {
        r = m3_CallV(ctors);
        if (r) { fail(out, VEIN_RUN_TRAP, "start", r); goto done; }
    }
    IM3Function main_fn;
    r = m3_FindFunction(&main_fn, runtime, "vein_main");
    if (r == m3Err_functionLookupFailed) {
        fail(out, VEIN_RUN_BAD_MODULE, "vein_main", "not exported; build with tools/build-mcu.sh");
        goto done;
    }
    if (r == m3Err_trapNativeStackOverflow) {
        out->status = VEIN_RUN_TOO_DEEP;
        snprintf(out->message, sizeof out->message, "out of C stack: vein_main nests its blocks too deep");
        goto done;
    }
    // Finding it compiles it, which can fail for reasons of its own: usually too little memory.
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "vein_main", r); goto done; }
    r = m3_CallV(main_fn);
    if (r == VEIN_TRAP_SLEEP || (r && strcmp(r, VEIN_TRAP_SLEEP) == 0)) {
        out->status = VEIN_RUN_STOPPED;
        snprintf(out->message, sizeof out->message, "deep sleep for %llu ms", (unsigned long long)(slept_us / 1000));
    } else if (r == VEIN_TRAP_STOP || (r && strcmp(r, VEIN_TRAP_STOP) == 0)) {
        out->status = VEIN_RUN_STOPPED;
        snprintf(out->message, sizeof out->message, "stopped for an upload");
    } else if (r == m3Err_trapNativeStackOverflow) {
        out->status = VEIN_RUN_TRAP;
        snprintf(out->message, sizeof out->message, "out of C stack: the program needs more than it got");
    } else if (r == m3Err_trapStackOverflow) {
        out->status = VEIN_RUN_TRAP;
        snprintf(out->message, sizeof out->message, "out of wasm3 stack (%u KB): calls nest too deep",
                 (unsigned)(VEIN_WASM3_STACK / 1024));
    } else if (r == m3Err_trapOutOfBoundsMemoryAccess && memory_limit != 0 && memory_limit < 65536) {
        out->status = VEIN_RUN_TRAP;
        snprintf(out->message, sizeof out->message, "out of memory: the program went past the %u KB this board could give it",
                 (unsigned)(memory_limit / 1024));
    } else if (r) {
        M3ErrorInfo info;
        m3_GetErrorInfo(runtime, &info);
        fail(out, VEIN_RUN_TRAP, r, info.message);
    } else {
        int32_t code = 0;
        m3_GetResultsV(main_fn, &code);
        out->status = VEIN_RUN_RETURNED;
        out->code = code;
        snprintf(out->message, sizeof out->message, "vein_main returned %d", (int)code);
    }
done:
    if (module && out->status != VEIN_RUN_BAD_MODULE) out->memory_bytes = (uint32_t)m3_GetMemorySize(module, 0);
    if (vein_host_before_free) vein_host_before_free();
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
}
