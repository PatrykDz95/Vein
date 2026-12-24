# Blood on microcontrollers

Blood compiles to native code for Linux, macOS and Windows, and to WebAssembly, but not for
microcontrollers. Vein bridges that gap with WebAssembly: your Blood program is built to a small
`.wasm` file, and **vein-runner**, an Arduino firmware with the [wasm3](https://github.com/wasm3/wasm3)
interpreter inside, runs it on the board. The board then works on its own, without a computer.

```
your Blood code ──blood build──▶ program.wasm ──USB──▶ vein-runner (wasm3) ──▶ pins, I2C, SPI, ADC
     needs { vein.Gpio, ... }       32-66 KB             on the ESP32           through Arduino
```

The program talks to the board through Vein's usual services (`vein.Gpio`, `vein.Pwm`,
`vein.I2c`, `vein.Spi`, `vein.Adc`, `std.sys.Clock`), so the same functions run on a Raspberry Pi,
on the board and in tests.

> **Status:** every part runs in CI: the Blood programs on wasm3 with a simulated board, the
> upload over a pseudo-terminal, the firmware compiled against the ESP32 and Pico Arduino APIs and
> cross-compiled for a Cortex-M0+. Nothing has run on a physical board yet.

## Boards

| Board | RAM | Status |
| --- | --- | --- |
| ESP32 (ESP32-DevKitC, NodeMCU-32S, ...) | 520 KB | Main target. About 300 KB free for programs |
| ESP32-S3, ESP32-C3, ESP32-C6 | 400-512 KB | Should work; an S3 with PSRAM has the most room |
| Raspberry Pi Pico 2 (RP2350) | 520 KB | Should work |
| Raspberry Pi Pico (RP2040) | 264 KB | Small programs only (see Memory) |
| ESP8266, Arduino Uno/Nano | 80 KB, 2 KB | No: a WebAssembly program needs at least 64 KB of memory |

## 1. Flash vein-runner (once)

1. Arduino IDE 2, Boards Manager: **esp32 by Espressif Systems**, version 3.0 or newer (the
   runner refuses to build on 2.x). For a Pico: **Raspberry Pi Pico/RP2040** by Earle Philhower.
2. Open `firmware/vein-runner/vein-runner.ino`. Everything it needs, wasm3 included, is in that
   folder; there is no library to install.
3. Pick your board and port. On a Pico, choose a **Flash Size** with a filesystem (for example
   "2MB (Sketch: 1MB, FS: 1MB)") so uploaded programs survive a reset.
4. Upload, then open the Serial Monitor at 115200 baud. You should see
   `vein-runner 0.1.0 ready` and the built-in program blinking the board's LED.

## 2. Write a program

A program is a package whose `vein_main` the firmware calls. Logic goes in plain functions, which
you can test on your computer with `vein.BoardSim`:

```blood
namespace mylamp

pub fn run() needs { vein.Gpio, std.sys.Clock, vein.BoardHal } fails { vein.Error } {
    vein.board_log("lamp: ready")
    let running: bool = true
    loop {
        if !running { break }
        if vein.Gpio.wait_edge(17, vein.Edge.Rising, std.time.seconds(60))?.is_some() {
            let _ = vein.lamp_step(17, 18, std.time.seconds(30))?
        }
    }
}

/// The firmware calls this after loading the program.
@export("vein_main")
pub fn vein_main() -> i32 {
    provide { std.Unsafe, vein.BoardSys, vein.BoardImports, vein.BoardClock, vein.Board } {
        try { run()?; 0i32 } catch { e => { vein.board_log("lamp: $e"); 1i32 } }
    }
}
```

```blood
Package {
    name: "mylamp"
    version: "0.1.0"
    ffi: Ffi { symbols: ["vein_main"] }
    deps: [Dep { name: "vein", source: .Git { url: "https://github.com/PatrykDz95/vein", tag: "v0.1.0", path: "vein" }, caps: [.Clock, .Fs, .Env, .Net], allow_ffi: true }]
}
```

Pins are the board's GPIO numbers. `vein.board_led()` gives the built-in LED's pin, if any. I2C
uses the board's default pins (GPIO 21 SDA and 22 SCL on an ESP32, GPIO 4 and 5 on a Pico). For
SPI, provide `vein.BoardSpi(cs_pin, speed_hz, mode)`.

Test it without a board:

```blood
test "motion lights the lamp for 30 s" {
    provide { vein.BoardSim, vein.BoardClock, vein.Board } {
        vein.BoardBench.schedule(17, true, 2_000_000)      // motion at 2 s
        ...
    }
}
```

## 3. Build and upload

```sh
tools/mcu run path/to/mylamp /dev/ttyUSB0     # build, upload, show what the board prints
tools/mcu watch path/to/mylamp /dev/ttyUSB0   # the same, again every time you save a .blood file
tools/mcu sim path/to/mylamp -- --at 2000:17=1 --stop-after 40000   # on a simulated board
tools/mcu build path/to/mylamp lamp.wasm      # just the .wasm
```

`tools/mcu` builds without SIMD (wasm3 has none), with a 32 KiB stack instead of Blood's 1 MiB
default (`VEIN_STACK_SIZE` to change), optimised for size; it needs `wasm-ld` (the `lld`
package). The uploader sends the program, the board checks its CRC-32, saves it to flash and runs
it, and the board's console shows up in your terminal. With `watch`, a save is on the board two or
three seconds later. Opening the port resets most ESP32 boards; the runner listens for an upload
for 1.5 s after a reset, and whenever a running program sleeps or waits. The pieces underneath
are `tools/build-mcu.sh` and `blood run upload.main -- PORT FILE`.

`sim` runs the program on vein-sim: the runner's own wasm3 glue on a simulated board, with inputs
scripted as `--at MS:PIN=LEVEL`, a BME280 (`--bme280`) and an SSD1306 (`--ssd1306`).

## Memory

Measured with the same wasm3 build on a 32-bit simulated board (`firmware/host-test`):

| Program | Size | Heap while running | C stack |
| --- | --- | --- | --- |
| Blink (built in, read from flash) | 66 KB | ~150 KB | 7 KB |
| Motion lamp (uploaded) | 67 KB | ~206 KB | 7 KB |
| Weather station with display (uploaded) | 32 KB | ~220 KB | 23 KB |

Each program gets 64 KB of WebAssembly memory, the smallest a module can have; wasm3's compiled
code takes most of the rest. An uploaded program also sits in RAM. The runner gives the ESP32's
loop task 48 KB of stack. On a first-generation Pico, with about 260 KB in all, expect only small
programs to fit.

## Limits

- One program at a time, single-threaded. A program should sleep or wait in its loops: that is
  when the runner checks for a new upload.
- Inputs are polled about once a millisecond for `wait_edge`, so a shorter pulse can be missed.
- wasm3 interprets, roughly 10x slower than native code: fine for sensors, displays and motors,
  not for bit-banged protocols with microsecond timing (WS2812 LEDs need a firmware function).
- PWM: exact frequency and 14-bit resolution on an ESP32 (servos included); on a Pico one frequency
  for all pins; on other boards the core's fixed frequency with 8 bits.
- No Wi-Fi API for programs yet.

## Design choices

These are the findings behind vein-runner, from a survey of WebAssembly on microcontrollers in
December 2026.

**wasm3, carried inside the firmware.** It runs on the widest range of boards through Arduino, its
Arduino library documents about 64 KB of flash and 10 KB of RAM as its minimum, and its main
repository is developed again in 2026 after a minimal-maintenance period. It supports the
proposals Blood's WebAssembly uses (bulk memory, sign extension, non-trapping conversions) but not
SIMD, so `build-mcu.sh` turns SIMD off. The runner carries a fixed copy of wasm3's source, so what
CI tests is what the board runs.

**Not WAMR, yet.** The Bytecode Alliance's runtime is faster, near native with ahead-of-time
compilation for Xtensa and RISC-V, and Espressif ships it as an ESP-IDF component. Its Arduino
packaging covers only the ESP32 and ESP32-S3 and is new. It is the planned second runner for
speed on the ESP32.

**Not native Blood.** Compiling Blood straight to Xtensa or RISC-V would need new targets in the
compiler, which Anomaly does not take outside contributions to.

**Not wasm2c, yet.** Translating the program to C and compiling it into the firmware gives native
speed and less RAM, but every change then needs a reflash. It is planned as a release mode, next to
the upload-and-run development loop.

**The upload loop.** Live reloading is what makes VMs on microcontrollers pleasant: Toit's Jaguar
updates ESP32 code over Wi-Fi in seconds, and WARDuino added live code updates and remote debugging
to WebAssembly for Arduino boards. vein-runner starts with USB; Wi-Fi uploads are next.

**What to avoid.** Boards under 100 KB of RAM (WebAssembly pages are 64 KB; smaller pages are a
proposal that wasm3 supports but Blood's allocator does not use), the ESP32 Arduino core 2.x (its
PWM API differs), microsecond-timed protocols in the program, and programs that never sleep.

Sources: [wasm3](https://github.com/wasm3/wasm3), [wasm3 for Arduino](https://github.com/wasm3/wasm3-arduino),
[WAMR on ESP-IDF](https://components.espressif.com/components/espressif/wasm-micro-runtime),
[WAMR for ESP32 Arduino](https://github.com/mlaass/wamr-esp32-arduino),
[WARDuino](https://github.com/TOPLLab/WARDuino), [Toit Jaguar](https://github.com/toitlang/jaguar),
[wasm2c on embedded](https://github.com/wasm3/embedded-wasm-apps),
[custom page sizes in wasm-ld](https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20250224/1578948.html),
[ESP32 Arduino LEDC API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/ledc.html).
