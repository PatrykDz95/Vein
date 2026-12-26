# Hardware checklist

**Short on time?** For an ESP32 (C3, C6 and S3 too) or a Pico, unpack `vein-board-test.zip` from the
latest release and run `python3 board_test.py`. It flashes the board, checks what needs no wires in
about four minutes and writes `board-report.txt` to paste into an issue. The rest of this list goes further.

CI runs the real firmware on an emulated ESP32, ESP32-C3 and Raspberry Pi Pico, and on Wokwi's
simulated ESP32s with Wi-Fi, but those have no radio noise, no power supply and no loose wires. None of
it has run on a real board yet. This
list takes one session with a board and covers everything in the order it builds up, from flashing
to TLS. Each step says what to
expect. Paste the terminal output of any step that differs into an issue, together with the
board's name; that is all that is needed to fix it.

Steps 1-4 need only the board and a USB cable. The rest need the parts named. Skip what you don't
have.

## 1. Flash and start

Flash the runner (docs/tutorial.md, step 2), then:

```sh
tools/mcu monitor /dev/ttyUSB0
```

Expect, after a reset:

```
vein-runner 0.3.0 ready: ABI 2, programs up to ...
```

followed by a line about free memory, then the built-in blink (the LED changes every 1.4 s).
**Note** the free-memory line and whether the board has PSRAM.

On an ESP32-C3, C6 or S3 whose USB connector goes straight to the chip (a C3 SuperMini, say) the
port is `/dev/ttyACM0`. No emulator has that port, so steps 1 and 2 over it are worth the most on
such a board: **note** whether the first upload works, and one right after a reset.

## 2. Upload, and change a program live

```sh
tools/mcu run examples/mcublink /dev/ttyUSB0
```

Expect the upload to finish, the LED to blink, and when you stop the program (Ctrl+C, then reset),
a line `C stack: N KB used of M KB`. **Note** N and M. Then run `tools/mcu watch examples/mcublink
/dev/ttyUSB0`, change `millis(1400)` to `millis(300)` in `examples/mcublink/main.blood` and save:
the board should blink faster about 2 s later.

## 3. Speed

```sh
tools/mcu run examples/mcubench /dev/ttyUSB0
```

Expect four lines starting with `bench:`. **Paste the `bench: summary` line**: it shows how fast
Blood runs on this board and decides whether a faster interpreter is worth the work. On an ESP32,
an ESP32-S3 or the first Pico (no tail calls) it should be roughly a third of what an ESP32-C3/C6
or Pico 2 does at the same clock.

## 4. Button and LED

A push button from GPIO 4 to ground:

```sh
tools/mcu run examples/mcutoggle /dev/ttyUSB0
```

A click turns the LED on and the next turns it off, about 0.4 s after each click; a long press
turns it off. Expect `toggle: on` and `toggle: off` in the log.

## 5. Wi-Fi

```sh
tools/mcu wifi /dev/ttyUSB0 MyWifi password
tools/mcu scan
tools/mcu run examples/mcublink tcp:vein-xxxxxx.local
```

Expect `wifi: connected, <address> (vein-xxxxxx.local)`, the board listed by `scan`, and the
upload to work without the cable. **Note** the free-memory line after Wi-Fi connects.

## 6. Sensors and displays

Whichever you have; the wiring is at the top of each example's `main.blood`.

| Parts | Command | Expect |
| --- | --- | --- |
| BME280 and SSD1306 (I2C) | `tools/mcu run examples/mcuweather PORT` | Temperature, humidity and pressure on the display, every 2 s |
| HC-SR04 and a WS2812 strip | `tools/mcu run examples/mcuparking PORT` | More LEDs light as something comes closer |
| PIR sensor and an LED | `tools/mcu run examples/mculamp PORT` | The LED lights for 30 s after motion |
| DS18B20 on GPIO 4 with a 4.7 kOhm pull-up, or a DHT22 | The sensor's snippet in docs/microcontrollers.md | A reading close to the room's, every time |
| Rotary encoder and a servo | `tools/mcu run examples/mcuknob PORT` | The servo turns 5 degrees a click, a click on the knob sends it back to the middle. Also turn it fast: no steps should be lost |
| DS3231 and a 16x2 LCD on a backpack | `tools/mcu run examples/mcuclock PORT` | Date, weekday, time and temperature, the seconds ticking |

On a Pico, the encoder's A and B must be on neighbouring pins for hardware counting.

## 7. MQTT and Home Assistant

With a broker on your network (Mosquitto, or Home Assistant's add-on), set `BROKER` at the top
of `examples/mcunet/main.blood` and a BME280 on I2C, then `tools/mcu run examples/mcunet PORT`.
Expect `mqtt: connected to ...`, a reading published every 10 s, and in Home Assistant a new
device with its sensors. On a plain ESP32 without PSRAM, **note** the `lowest free memory` line: 17 KB in
the emulator, and here is where a real board's Wi-Fi shows.

## 8. TLS

With a free HiveMQ Cloud cluster (or any broker on port 8883 with a Let's Encrypt certificate),
set `BROKER`, `USER` and `PASSWORD` at the top of `examples/mcucloud/main.blood` and run it. Expect `mqtt:
connected` over TLS. If it fails, the log says why (certificate, time, memory). **Paste** those
lines.

## 9. Deep sleep

Add `vein.board_deep_sleep(std.time.seconds(10))?` at the end of a program's `run`. Expect the
board to go quiet for 10 s, then start the program again from the beginning. On an ESP32 the
current should drop to microamps while it sleeps.

## 10. A Raspberry Pi instead

On 64-bit Raspberry Pi OS with the settings from the README's Raspberry Pi section, run `blood run
blink.main` (LED on GPIO 18), `lamp.main` (PIR on GPIO 17) and `weather.main` (BME280 on I2C). On a
Pi 4 or older, build them on a PC with `BLOOD_CPU=generic`. **Note** the model and `uname -r`. A Pi 5
is the one worth trying: CI covers a Pi 3 and a Pi 4 in an emulator, but there is none for a Pi 5.

## What to send back

- The board and its variant (for example "ESP32-WROOM-32, no PSRAM", "ESP32-C3 SuperMini",
  "Pico W").
- The `bench: summary` line.
- The free-memory lines from steps 1 and 5, and the `C stack` lines.
- The output of any step that did not do what it says here.
