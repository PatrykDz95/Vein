// The board's side of the ABI in vein_abi.h: each import checks the program's pointers, then
// calls the board (vein_board.h). Sleeping and waiting happen in 10 ms slices with vb_poll in
// between, so a new upload can stop a running program.
#include <stdio.h>
#include <string.h>

#include "wasm3.h"
#include "vein_abi.h"
#include "vein_board.h"
#include "vein_host.h"

static const char VEIN_TRAP_STOP[] = "vein: stopped for an upload";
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

static void fail(vein_run_result* out, vein_run_status status, const char* what, const char* why) {
    out->status = status;
    snprintf(out->message, sizeof out->message, "%s: %s", what, why ? why : "?");
}

// Binds every import the module has; one it does not import is not an error.
static M3Result link_imports(IM3Module module) {
    M3Result r;
#define VEIN_LINK(name, sig, fn)                                         \
    r = m3_LinkRawFunction(module, "env", #name, sig, &fn);              \
    if (r && r != m3Err_functionLookupFailed) return r;
    VEIN_IMPORTS(VEIN_LINK)
#undef VEIN_LINK
    return m3Err_none;
}

void vein_host_run(const uint8_t* wasm, size_t len, vein_run_result* out) {
    memset(out, 0, sizeof *out);
    IM3Environment env = m3_NewEnvironment();
    if (!env) { fail(out, VEIN_RUN_BAD_MODULE, "wasm3", "out of memory"); return; }
    IM3Runtime runtime = m3_NewRuntime(env, VEIN_WASM3_STACK, NULL);
    if (!runtime) { fail(out, VEIN_RUN_BAD_MODULE, "wasm3", "out of memory"); m3_FreeEnvironment(env); return; }
    IM3Module module = NULL;
    M3Result r = m3_ParseModule(env, &module, wasm, (uint32_t)len);
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "parse", r); goto done; }
    r = m3_LoadModule(runtime, module);
    if (r) { m3_FreeModule(module); fail(out, VEIN_RUN_BAD_MODULE, "load", r); goto done; }
    r = link_imports(module);
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "link", r); goto done; }

    IM3Function ctors;
    if (m3_FindFunction(&ctors, runtime, "__wasm_call_ctors") == m3Err_none) {
        r = m3_CallV(ctors);
        if (r) { fail(out, VEIN_RUN_TRAP, "start", r); goto done; }
    }
    IM3Function main_fn;
    r = m3_FindFunction(&main_fn, runtime, "vein_main");
    if (r) { fail(out, VEIN_RUN_BAD_MODULE, "vein_main", "not exported; build with tools/build-mcu.sh"); goto done; }
    r = m3_CallV(main_fn);
    if (r == VEIN_TRAP_STOP || (r && strcmp(r, VEIN_TRAP_STOP) == 0)) {
        out->status = VEIN_RUN_STOPPED;
        snprintf(out->message, sizeof out->message, "stopped for an upload");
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
    m3_FreeRuntime(runtime);
    m3_FreeEnvironment(env);
}
