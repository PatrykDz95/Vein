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

> **Status:** the real firmware runs in CI on an emulated ESP32, ESP32-C3 and Raspberry Pi Pico: it
> boots, takes programs over its serial port, runs them and keeps them across a reset. On
> [Wokwi](https://wokwi.com)'s simulated ESP32, S3, C3 and C6 it also joins a Wi-Fi network and talks
> MQTT over TLS to a broker on the internet. Nothing has run on a physical board yet:
> [tools/board-test](../tools/board-test/README.txt) tries yours in four minutes.

## Boards

| Board | RAM | Status |
| --- | --- | --- |
| ESP32-C3, ESP32-C6 (RISC-V) | 400-512 KB | Best fit: wasm3 runs with tail calls, so programs need little C stack |
| Raspberry Pi Pico 2 W, Pico 2 (RP2350) | 520 KB | Best fit, for the same reason; Wi-Fi on the 2 W |
| ESP32, ESP32-S3 with PSRAM | 520 KB, 512 KB + PSRAM | Good: the program's heap goes to PSRAM |
| ESP32, ESP32-S3 (Xtensa) | 520 KB, 512 KB | Good: every example fits; RAM, not stack, is the limit (see Memory) |
| Raspberry Pi Pico W, Pico (RP2040) | 264 KB | Good without a network; with Wi-Fi, RAM is the limit |
| ESP8266, Arduino Uno/Nano | 80 KB, 2 KB | No: too little RAM for wasm3 and a program |

## 1. Flash vein-runner (once)

1. Arduino IDE 2, Boards Manager: **esp32 by Espressif Systems**, version 3.2.1 or newer (the
   runner refuses to build on 2.x; CI builds it on 4.0.0 and checks 3.3.13). For a Pico:
   **Raspberry Pi Pico/RP2040** by Earle Philhower (CI: 6.5.0).
2. Open `firmware/vein-runner/vein-runner.ino`. Everything it needs, wasm3 included, is in that
   folder; there is no library to install.
3. Pick your board and port. On an ESP32, set **Tools > Partition Scheme** to
   "Huge APP (3MB No OTA/1MB SPIFFS)": the runner, with Wi-Fi and wasm3, does not fit the default
   1.2 MB, and the 1 MB partition after it keeps uploaded programs. On a board with PSRAM
   (ESP32-WROVER, most ESP32-S3 boards), also turn **Tools > PSRAM** on: programs then get far
   more room. On a Pico, choose a **Flash Size**
   with a filesystem (for example "2MB (Sketch: 1MB, FS: 1MB)") so uploaded programs survive a
   reset.
4. Upload, then open the Serial Monitor at 115200 baud. You should see
   `vein-runner 0.3.0 ready: ABI 2, ...` and the built-in program blinking the board's LED.

**Without the Arduino IDE.** Each release has the runner built for every board, and so does
each CI run (Actions, the run, Artifacts):

- ESP32 boards: `vein-runner-esp32.bin` (or `-esp32-psram` for one with PSRAM, such as a WROVER,
  `-esp32c3`, `-esp32c6`, `-esp32s3-psram` for an S3 with octal PSRAM, such as N8R8 or N16R8) is the whole flash image. Write it at 0x0 with
  `pip install esptool` and `esptool write-flash 0x0 vein-runner-esp32.bin`, or from the browser
  with Espressif's [esptool-js](https://espressif.github.io/esptool-js/).
- Picos: hold BOOTSEL while plugging the board in, then copy `vein-runner-pico.uf2` (or
  `-picow`, `-pico2`, `-pico2w`) onto the drive that appears.

ESP32-C3, C6 and S3 boards have a USB-serial chip, the chip's own USB port, or both. The runner
listens and prints on both, so either connector works. Leave the USB pins alone in your programs:
GPIO 18 and 19 on a C3, 12 and 13 on a C6, 19 and 20 on an S3.

Programs need the runner they were built for: one that uses a function the runner lacks is
refused when it loads, with the function's name. Reflash the runner after updating Vein.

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
uses the board's default pins (GPIO 21 SDA and 22 SCL on an ESP32, GPIO 4 and 5 on a Pico) at
100 kHz, up to 256 bytes each way in one call (`Io { code: 90 }` for more). For SPI, provide
`vein.BoardSpi(cs_pin, speed_hz, mode)`; a speed the board cannot go down to (738 Hz on a Pico)
fails `Io { code: 22 }`.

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

`tools/mcu` builds without SIMD (wasm3 has none), with an 8 KiB stack instead of Blood's 1 MiB
default (`VEIN_STACK_SIZE` to change), optimised for size; it needs `wasm-ld` (the `lld`
package). The uploader sends the program, the board checks its CRC-32, saves it to flash and runs
it, and the board's console shows up in your terminal. With `watch`, a save is on the board two or
three seconds later. Opening the port resets most ESP32 boards; the runner listens for an upload
for 1.5 s after a reset, and whenever a running program sleeps or waits. The pieces underneath
are `tools/build-mcu.sh` and `blood run upload.main -- PORT FILE`.

`sim` runs the program on vein-sim: the runner's own wasm3 glue on a simulated board, with inputs
scripted as `--at MS:PIN=LEVEL`, a BME280 (`--bme280`), an SSD1306 (`--ssd1306`), an echo for
`pulse_in` (`--pulse PIN=US`), a DHT22 (`--dht`), a DS18B20 (`--ds18b20 PIN[=CENTI]`) and LED
strips, which it prints. Network connections are real ones from your computer;
`--connect-to HOST:PORT` sends them all somewhere else, `--offline` takes the board off Wi-Fi.

## 4. Wi-Fi (ESP32, Pico W)

Give the board your network once, over USB. It saves it to flash and connects on every start:

```sh
tools/mcu wifi /dev/ttyUSB0 MyWifi password
```

```
upload: Wi-Fi settings saved on the board; it is connecting
board: vein: wifi: connected, 192.168.1.57 (vein-a1b2c3.local), uploads on port 4242
```

Or from a browser that can talk to serial ports (Chrome, Edge, Firefox 151): the runner speaks
[Improv Wi-Fi](https://www.improv-wifi.com/serial), so "Connect device to Wi-Fi" on that page, or
[ESP Web Tools](https://esphome.github.io/esp-web-tools/) after installing, lists the networks the board
hears and joins the one you pick. A network the board could not join is not saved.

From then on, upload and watch without a cable. `tools/mcu scan` lists the boards on your
network (it needs `avahi-browse` from avahi-utils on Linux, or `dns-sd` on macOS), and
`tools/mcu monitor PORT` only shows what a board prints. The `.local` name works on macOS and on Linux with
Avahi (most desktops); otherwise use the address:

```sh
tools/mcu run path/to/mylamp tcp:vein-a1b2c3.local
tools/mcu watch path/to/mylamp tcp:192.168.1.57
```

The connection that uploaded a program also gets its log, as the USB port does. A newer
connection replaces an older one, so a laptop that went to sleep mid-session doesn't lock you out.
Uploads over Wi-Fi are not authenticated: anyone on your network can send the board a program, as
anyone with the cable can. Keep boards on a network you trust.

Programs use the network through `vein.Net`, with the MQTT and HTTP clients on top:

```blood
pub fn report(reading: str) needs { vein.Net, std.sys.Clock, vein.BoardHal } fails { vein.Error } {
    if !vein.board_online() { return }
    let m = vein.Mqtt.connect("192.168.1.10", 1883, "garden", 60)?
    m.publish("garden/soil", reading, false)?
    m.disconnect()?
}
```

`examples/mcunet` publishes BME280 readings to a broker every 10 seconds, and announces them to
Home Assistant (MQTT discovery), so with HA's Mosquitto add-on the board shows up as a device with
three sensors and an online/offline state, with nothing to configure in HA. A program can test
these against `vein.BoardSim`, which records what was sent and replays what you queue with
`net_reply`; on your computer the same code runs with `vein.HostNet`.

### TLS

For a hosted broker or an https API, `vein.Tls` opens connections that the firmware encrypts
(mbedTLS on an ESP32, BearSSL on a Pico W), and the MQTT and HTTP clients have variants for it:
`Mqtt.connect_tls`, `Mqtt.connect_tls_login` (user name and password, which HiveMQ Cloud and
similar brokers ask for), `Mqtt.connect_tls_with_will`, `vein.https_get` and `vein.https_post`.
`examples/mcucloud` sends BME280 readings to HiveMQ Cloud's free plan this way.

```blood
let login = vein.MqttLogin { user: "vein", password: "..." }
let m = vein.Mqtt.connect_tls_login("xyz.s1.eu.hivemq.cloud", 8883, "garden", 60, login, vein.ISRG_ROOT_X1)?
```

- **The server's certificate is always checked**, against the authority certificate you pass
  (PEM; several may be pasted one after another). `vein.ISRG_ROOT_X1`, the root of Let's
  Encrypt, covers HiveMQ Cloud and most sites. For another server, ask its operator which root
  it uses, or run `openssl s_client -showcerts -connect HOST:PORT`: the root is the issuer of
  the last certificate it shows, and its authority publishes it. There is no mode that skips
  the check; a missing or malformed certificate fails `Io { code: 22 }`.
- **RAM:** a TLS session takes about 24 KB on an ESP32 and 40 on a Pico W, so a board keeps two at
  most (`Io { code: 24 }` for a third). The handshake peaks at 44 KB with Let's Encrypt's chain, so an
  ESP32 refuses one with less than 48 KB free (`Io { code: 12 }`). On an ESP32 without PSRAM the
  runner sets that much aside before it starts a program that can open one, so such a program may get
  less than its 64 KB of memory: 30-42 KB for the ones tried on a plain ESP32, and it says how much.
  For more than that take one with PSRAM or a Pico 2 W.
- **Time:** certificates have dates, so the board asks NTP servers (pool.ntp.org) for the time once
  Wi-Fi is up. A Pico W needs it to check a certificate and fails `Io { code: 62 }` if no answer
  comes. An ESP32 waits up to 7 s for it, then goes on without looking at the dates and says so in
  the log. (Its mbedTLS is built without date checks; vein-runner makes them itself.)
- A failed handshake or certificate check fails `Io { code: 71 }`, and the board's log says why.
- CI runs all of this on an emulated ESP32 against Mosquitto and HTTPS servers
  (`firmware/emu-test/net`): the right certificate, one of another authority, for another host, and
  out of date.
- In `vein-sim` and `vein.BoardSim` a TLS connection is a plain one, so tests run against a fake
  broker; `vein.BoardBench.tls_cas()` shows the certificate each was to check against. On a
  computer `vein.HostNet` fails `Unsupported`: Blood's std has no TLS client yet.

## Deep sleep

For a sensor on a battery: `vein.board_deep_sleep(std.time.seconds(600))?` powers an ESP32 down to
microamps; when the time is up it starts afresh and runs the saved program again from the
beginning, so nothing in memory survives. `vein.board_woke_from_sleep()` tells a wake-up from a
power-on, and after waking the runner skips its 1.5 s wait for an upload (uploads still arrive
while the program runs). A Pico has no deep sleep in vein-runner yet: it waits and restarts, so
programs behave the same but save no power.

```blood
let r = vein.Bme280.open(vein.BME280_ADDR)?.read()?
let m = vein.Mqtt.connect("192.168.1.10", 1883, "garden", 60)?
m.publish("garden/air", r.text(), false)?
m.disconnect()?
vein.board_deep_sleep(std.time.seconds(600))?
```

## Devices with microsecond timing

wasm3 is too slow to bit-bang these, so the runner does the timed part and the program gets the
result:

| Device | Call | Boards |
| --- | --- | --- |
| HC-SR04 ultrasonic distance | `vein.hcsr04_mm(trig, echo)?`: millimetres, `.None` without an echo | all |
| DHT11, DHT22 | `vein.dht_read(pin, .Dht22)?`: tenths of a °C and % | all |
| DS18B20 (1-Wire) | `vein.ds18b20_read(pin)?`: hundredths of a °C | all |
| WS2812, NeoPixel | `vein.Strip.new(pin, count)`, `set`, `fill`, `show` | ESP32 (RMT), Pico (PIO; not the Pico W's onboard LED) |
| Any pulse | `vein.Pulse.measure(pin, high, timeout)?`: microseconds | all |
| Rotary encoder, counted in hardware | `e.read()?` / `e.wait(d)?` on a `vein.Encoder` | ESP32, S3, C6 (PCNT), Pico (PIO; A and B on neighbouring pins) |

The HC-SR04 needs 5 V; put a divider (1 kΩ and 2 kΩ) on its echo line before an ESP32 pin. DHT and
DS18B20 need a 4.7 kΩ pull-up on the data line.

A rotary encoder can be counted by the board itself, so a knob turned fast loses nothing however
seldom the program looks: `Encoder.read` and `Encoder.wait` (with `vein.QuadCounter` in the
function's `needs`) take a hardware counter on first use. The ESP32, ESP32-S3 and C6 count in the
pulse counter, every change of A and B, with a 1 µs glitch filter. A Pico runs the pico-examples
quadrature program on a free PIO state machine, which reads two neighbouring pins, so put A and B
on, say, GPIO 18 and 19. There are four counters; the same pins share one. Where the board has none
for them (an ESP32-C3, a Pico with A and B apart, all four taken) `read` and `wait` poll the pins
as `poll` and `track` do, which wants a call every millisecond or so. `e.in_hardware()` says which.

## Memory

Measured with the real firmware on emulated boards (`firmware/emu-test`, in CI on every push), with
no Wi-Fi:

| Program | Size | C stack used: ESP32, ESP32-C3, Pico | Least free RAM: ESP32, ESP32-C3, Pico |
| --- | --- | --- | --- |
| Button toggle, from the tutorial | 21 KB | 7, 6, 5 KB | 86, 48, 88 KB |
| Benchmark | 21 KB | 7, 6, 5 KB | 86, 35, 76 KB |
| Parking sensor, HC-SR04 and WS2812 | 23 KB | Pico: 6 KB | Pico: 78 KB |
| Knob: encoder, servo, LED | 28 KB | 12, 10, 9 KB | 79, 42, 65 KB |
| Weather station with display | 32 KB | Pico: 11 KB | Pico: 53 KB |

And on an ESP32 with the network on (see Wi-Fi below), without and with PSRAM:

| Program | Size | C stack used | Least free RAM |
| --- | --- | --- | --- |
| Weather station with display | 32 KB | 13 KB | 25, 88 KB |
| BME280 to MQTT, with Home Assistant discovery | 46 KB | 11 KB | 30, 86 KB |
| BME280 to MQTT over TLS | 37 KB | 14 KB | 41, 54 KB |

(The runner keeps some free for the radio and for TLS, and gives the program the rest, so the least there
is says little about how much more would fit.)

A program starts with about 221 KB free on a plain ESP32, 250 KB on an ESP32-C3 and 242 KB on a
Pico. Out of that come its C stack, its WebAssembly memory, and wasm3's compiled code: up to 1.7
times the program's size, plus about 28 KB. A plain ESP32 has 50 KB more for that code: instruction
RAM, which the runner frees by leaving wasm3's own operations in flash.

**Compact code.** wasm3 as it comes writes the address of each operation and the number of each slot
as a word, which made the code up to 2.7 times the program's size. Without PSRAM vein-runner's wasm3
writes 16-bit units instead, an operation as its place in a table of the ones in use. The MQTT example
takes 45 KB less that way. On an emulated ESP32 and ESP32-C3 the benchmark runs as fast as before, on a
Pico 5% slower. With PSRAM there is room for the wide code, and it stays.

**WebAssembly memory** comes in pages of 64 KB, and one is a lot for these boards: an ESP32's
largest free block is about 107 KB. The examples touch 13 KB of theirs, so where RAM is short the
runner backs only part of the page, 16 KB at least, and says so when the program ends (`RAM is
short here: the program had 16 KB of memory instead of 64`). A program that goes past its part stops
with `out of memory`. A second page is out of reach without PSRAM.

**C stack and tail calls.** wasm3 moves from one instruction to the next with a tail call. GCC
15 and later guarantee those (`musttail`) on RISC-V (ESP32-C3, C6) and on the Pico 2's Cortex-M33,
and the Arduino cores ship GCC 15 (ESP32) and 16 (Pico); an older GCC gets the trampoline below
there too. Tail calls are impossible on Xtensa
(ESP32, ESP32-S3), whose register windows rule it out
([wasm3 #74](https://github.com/wasm3/wasm3/issues/74)), or on the first Pico's Cortex-M0+.
There each instruction would cost a stack frame until its function returned: the MQTT example
needed 133 KB. vein-runner's wasm3 instead hands each next instruction back to a dispatch loop
(a trampoline), so the stack grows with calls and loops alone: the last column, from a sim built
without tail calls (x86 frames, which err high), next to one built with them (clang). The price is
speed: on the sim a tight loop runs at about a third of the speed it has with tail calls (0.50 s
against 0.16 s for 20 million rounds), where nested calls managed 0.21 s. On Xtensa, whose deep
call chains spill register windows, nested calls would lose some of that lead. Programs that mostly
wait on pins and the network won't notice; for number crunching pick a board with tail calls.

So the runner gives each program a C stack of its own, sized for the board, rather than the
loop task's:

| Board | C stack per program |
| --- | --- |
| ESP32, ESP32-S3 with PSRAM | 64 KB: wasm3's heap goes to PSRAM |
| Other ESP32 boards | 40 KB, or 28 where RAM is short, as with Wi-Fi on |
| Pico 2 (RP2350) | 64 KB |
| Pico (RP2040) | 40 KB |

wasm3 is told where that stack ends and checks it at calls, loops and before compiling a function,
so a program that needs more, such as one that recurses deeply, stops with `out of C stack`. Below
the last check it keeps a margin for what runs in between, the board's own functions included: a
quarter of the stack, at most 16 KB. Compiling blocks nested very deep takes C stack too: an ESP32
then starts the program again on a larger one, and refuses it if there is no room (`vein_main nests
its blocks too deep`). Should something run past the margin all the same, an ESP32's stack canary or a Pico 2's MSPLIM stops the board, while an RP2040 has no such guard. After each program
the runner logs how much it used: `C stack: 14 KB used of 40 KB`. If a program crashes the board all the same, the runner does not
start it again by itself after the restart (an ESP32 would otherwise crash and restart for ever):
reset, or upload a program, to run one.

**Code size is memory.** wasm3 compiles each function a program calls, so a program's WebAssembly
size shows up in RAM as well. Two things in std are large: converting bytes to `str`
(`std.bytes.to_str`, 48 KB of code for its fast UTF-8 validator) and formatting integers (`"$n"`,
4 KB). Vein has small ones of its own, which its drivers, `Mqtt.poll` and `HttpResponse.text` use:
`vein.text_of(bytes)`, `vein.push_digits` and `vein.fixed(2508, 100, 2)`. On a plain ESP32 with
Wi-Fi they are worth using in a program too.

**Programs stay in flash.** An upload is saved to flash and run from there, mapped into memory, so
it takes no RAM. One too big for the RAM that is free goes to flash as it arrives, in the place of
the saved program. On an ESP32 that is the partition after the app (the "spiffs" one), and Wi-Fi
settings go to NVS; on a Pico both go to the flash set aside for a file system.

**Wi-Fi** takes about 45 KB of an ESP32's heap
([measured on arduino-esp32 3.0.7](https://forum.arduino.cc/t/esp32-using-more-than-50-000-bytes-of-memory-for-wifi/1378106):
about 311 KB free before, 264 KB after), and name lookup, mDNS and the time some more. CI runs the
MQTT examples on an emulated plain ESP32 with the network on: Wi-Fi's own buffers are allocated and
QEMU's Ethernet card stands in for the radio, which leaves 150 KB, 71 less than without. They fit, and
they do on Wokwi's simulated radio; on a real board that is still to be seen. With PSRAM, or on a Pico 2 W, there is plenty. The runner logs the free heap when a program starts and the
lowest point while it ran.

## Limits

- One program at a time, single-threaded. A program should sleep or wait in its loops: that is
  when the runner checks for a new upload.
- Inputs are polled about once a millisecond for `wait_edge`, so a shorter pulse can be missed.
  Encoders are counted in hardware where the board can (above); elsewhere they are polled too.
- wasm3 interprets, roughly 10x slower than native code: fine for sensors, displays and motors,
  not for bit-banged protocols with microsecond timing. The ones above are firmware functions;
  others (IR remotes, for one) would need one too.
- Interrupts are off for a DHT or 1-Wire transfer (about 5 ms and 1 ms), so Wi-Fi traffic waits.
- PWM: on an ESP32 exact frequencies from 5 Hz with up to 14 bits (servos included), four
  frequencies at a time; on a Pico 12 Hz and up with up to 16 bits (servos included), where pins 0
  and 1, 2 and 3 and so on share a frequency, and pins 16 apart are the same output; on other boards the core's fixed frequency with 8 bits.
- Network: four TCP connections and two TLS ones at a time. HTTP is 1.0 with `Content-Length`
  bodies (no chunked responses). Wi-Fi on ESP32, Pico W and Pico 2 W only.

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
