# Changelog

## Unreleased

- The firmware runs on [Wokwi](https://wokwi.com)'s simulated ESP32, S3, C3 and C6 too
  (`firmware/emu-test/wokwi.py`, the `wokwi` workflow, by hand and for releases), with a Wi-Fi radio,
  the internet and an LED strip, the ESP32 also with a button, an encoder, a servo, a clock chip and an
  LCD. That was the first run ever of the S3 and C6 builds. MQTT over TLS to a public broker works on
  all four. What it found:
  - ESP32s without PSRAM: a program could be refused for want of memory with 187 KB free. The runner set
    64 KB aside for it, freed them and asked for as many again, which an ESP32's allocator can turn down;
    now the program gets the very block that was set aside
  - ESP32-C3: MQTT did not fit with Wi-Fi on. wasm3's own code took 51 KB of the chip's only RAM; it
    runs from flash now, which leaves a program 190 KB instead of 140
  - ESP32: today's Let's Encrypt chain, three certificates with a key of 4096 bits among them, took all
    the RAM a plain ESP32 has left, and what the log then said was that the certificate was bad. TLS
    takes 14 KB less now: the buffer for what it sends is 3 KB instead of 16.7. A handshake that runs
    out of RAM says so
  - ESP32: after a program that used the network the free RAM was in pieces, and the next one could be
    refused, or run without the RAM for TLS, until a reset. The network now forgets closed connections
    before a program starts, and a program's memory is set aside before anything else
  - A refused certificate is logged with the reason: expired, for another host, of another authority
  - ESP32 without PSRAM: the RAM a TLS handshake takes is set aside before the program starts, so it is
    still there, and in one piece, when the program connects
  - `Mqtt.connect` gives a slow broker 15 s to answer instead of 5
  - `ds3231_read` works the weekday out from the date: a clock set by other software often counts from
    Sunday, and showed a day too late
- Compiled programs take half the RAM they did on boards without PSRAM: wasm3 writes 16-bit units
  instead of words. The MQTT example takes 45 KB less, an ESP32-C3 has room for MQTT over TLS with
  Wi-Fi on, and a plain ESP32 keeps 41 KB free with it, where it had 8. As fast as before on an emulated
  ESP32 and C3, 5% slower on a Pico
- Where Wi-Fi leaves less than about 160 KB, a program gets the smaller C stack (28 KB), and the radio
  12 KB more to take packets with
- Wi-Fi can be set up from a browser, over the serial port: the runner speaks
  [Improv Wi-Fi](https://www.improv-wifi.com), so the installer page asks for the network right after
  installing. A network is saved only once the board is on it
- `tools/mcu wifi` after a wrong password: an ESP32 could go on looking for the old network and not take
  the new one until a reset
- `examples/mcubalcony`: a thermometer in Home Assistant, the README's new first example. It was run on
  an emulated ESP32 against a real Home Assistant 2026.12.3: the sensor turned up by itself, and showed
  as unavailable when the board went
- README: no longer says that Blood does not compile for microcontrollers. It does by now, for some, and
  the README says when that is the better choice
- An upload no longer waits for a board that is looking for its Wi-Fi, which took longer than the uploader
  keeps trying when the network was out of reach
- Pico W: joins networks without a password
- A real Raspberry Pi is tested with one command too (`tools/pi-check`, `vein-pi-test.tar.gz` in
  releases): pins, I2C, SPI and PWM, with two jumper wires if you have them, and a report to send. CI
  tries the script on an emulated Pi 3 and Pi 4
- `PwmSysfs`: a channel's first use could fail with `Io { code: 13 }` for a user who is not root, while
  the system was still handing the channel's files over
- A real ESP32 or Pico is tested with one command (`tools/board-test`, `vein-board-test.zip` in releases):
  it flashes the runner (a Pico's goes onto the drive its boot loader shows), repeats the emulator's
  checks on the board, tries your Wi-Fi if you like and writes a report to send, without the network's
  name. CI tries the script on an emulated ESP32 and an emulated Pico
- The browser installer (`site`) was tried in a real browser with an emulated ESP32 behind its serial
  port, from the first click to the board on its network
- There is firmware for a Pico 2 without Wi-Fi too (`vein-runner-pico2.uf2`)
- ESP32: a TLS connection counts as checked only if mbedTLS says so of its certificate too, whatever the
  handshake returned
- CI refuses certificates of the wrong kind on an emulated ESP32 without PSRAM too, where RAM is short
- From a second review, of the network changes:
  - ESP32: a program with some 100 blocks inside one another could crash the board while it was
    compiled; it gets more C stack now, or is refused with the reason
  - ESP32: Wi-Fi that came up only after the program had started never got the time, uploads over the
    network or its `.local` name
  - ESP32: a certificate's dates often went unchecked right after a start; the first connection now
    waits up to 7 s for the time. (It still goes on without, and says so, when no server answers)
  - ESP32: TLS started with less memory than its handshake takes; it asks for enough now, and errors in
    its setup are told apart from a refused connection
- The emulated Pico now talks to an MCP3008, chained MAX7219s and a mode 3 chip over SPI, to a
  DHT22, a DHT11, a DS18B20 and an HC-SR04 at both ends of their datasheets' timing, and to an
  EEPROM over I2C (`firmware/emu-test/devices`). What it found:
  - Pico: reading a DS18B20 stopped the board: arduino-pico's `delayMicroseconds` waits for a timer
    interrupt, and the bus was timed with interrupts off
  - DS18B20 powered from its data line: power came 11 us after the command, where the chip allows
    10, and after a short drop to 0 V
  - The first SPI transfer in modes 2 and 3 was one bit off: the clock's idle level rose while the
    chip was already selected
  - SPI at 0 Hz, or below the 738 Hz a Pico can make, stopped the board; now `Io { code: 22 }`
  - I2C writes longer than the board's buffer (128 bytes on an ESP32, 256 on a Pico) were cut short
    and reported as sent, and longer reads failed with a misleading error. Both take 256 bytes each
    way now, and more is `Io { code: 90 }`, on the simulators too
  - A DHT22 that takes over 100 us to answer was reported missing; its datasheet allows 200
- CI runs the real firmware on emulated boards (`firmware/emu-test`): an ESP32 and an ESP32-C3 in
  Espressif's QEMU, a Raspberry Pi Pico in rp2040js. It boots, takes uploads over its serial port,
  runs and replaces the examples, keeps the last one across a reset and survives broken programs; on
  the Pico the test also decodes the WS2812 waveform, servo pulses and encoder counts. What it found:
  - Every board: a program that could not be loaded (too little memory, say) was freed twice and
    crashed the board instead of being refused with the reason; "vein_main: not exported" was shown
    whenever the function could not be compiled
  - Pico: servos got 750 us every 10 ms instead of 1500 us every 20 ms, as arduino-pico raises any
    PWM frequency below 100 Hz; the weather, knob and cloud programs did not run at all (a wasm3
    limit); a BME280 at 0x77 was never found; saved programs were copied to RAM, leaving 1 KB for
    the weather station. Programs now run from flash there too, which loses programs and Wi-Fi
    settings saved by older runners
  - Pico 2 W: the released firmware had no space set aside to save programs
  - ESP32 with PSRAM: the firmware did not build (1 KB too much for its IRAM; CI builds and runs it
    now, and releases have `vein-runner-esp32-psram.bin`), and uploads were kept in PSRAM, from where
    writing them to flash was slow and sometimes failed
  - ESP32: with a servo and an LED at different frequencies, each write put the servo on the LED's
    frequency for a moment; a stack that just missed one RAM region left no 64 KB in one piece; an
    LED strip driver that never finished would have blocked uploads for good
- CI runs the runner's network side on an emulated ESP32 (`firmware/emu-test/net`): MQTT with Home
  Assistant discovery, MQTT over TLS, HTTP, HTTPS and uploads over TCP, against Mosquitto and servers
  that also misbehave. What it found:
  - The MQTT example did not fit a plain ESP32 with Wi-Fi on. Now it and the one over TLS do: the
    compiled code goes to 50 KB of instruction RAM that wasm3's operations took (they run from flash
    now), and a program's own stack is 8 KB (none of the examples uses 5), so that 16 KB of memory do
  - A program that subscribes to a topic or reads an HTTP response as text is 48 KB smaller, without
    std's UTF-8 validator; numbers with decimals and Home Assistant's JSON take less code too.
    Control characters in that JSON are all written `\u00XX`
  - A plain ESP32 could not take a program over 107 KB, or less with Wi-Fi on: it goes to flash as it
    arrives now
  - ESP32: an expired certificate passed, as the core's mbedTLS is built without date checks. The
    runner checks the dates, once it has the time from NTP
  - ESP32: a host name that does not exist was reported as a refused connection, not `UnknownHost`
  - `http_get` and the others waited for the timeout when a server kept the connection open, and
    returned a response cut short as if it were whole; they follow `Content-Length` now
- CI runs the Raspberry Pi backends on a real kernel (`tools/pi-test`): Ubuntu's Raspberry Pi kernel
  on an emulated Pi 3 and Pi 4, with devices on its I2C and SPI buses and the kernel's `gpio-sim` as
  the wiring. What it found:
  - `PwmSysfs` never worked outside tests: its writes went through a temporary file, which sysfs
    refuses, and it set the duty of a fresh channel before its period, which the kernel refuses.
    Changing the period no longer drops the output to 0 for a moment either, and a new channel is
    waited for until udev has given its files to the `gpio` group
  - A line or PWM channel the board does not have fails `BadLine`, as in the simulators, and errors
    from files carry their real code instead of 5
  - A pin that could not be switched between input and output left a closed descriptor behind
- ESP32-C3, C6 and S3: the runner uses the chip's own USB port as well as UART0, so boards with only
  that connector (a C3 SuperMini, say) show their output and take uploads
- A program gets part of its 64 KB page where RAM is short instead of not starting, and its stack is
  8 KB of that instead of 32 (`VEIN_STACK_SIZE` to change). 40 KB of C stack on ESP32 boards without
  PSRAM, 28 with Wi-Fi on, as the emulated ones use 14 KB at most
- From a review of these changes against the cores' sources, for real boards: PWM above 2.4 kHz
  works on the ESP32-C3, C6 and S3 (their PWM clock is 40 MHz, not 80), 100% brightness no longer
  overflows their duty counter, and the built-in RGB LED takes a brightness; an input that was a PWM
  output before is not driven when the program ends; the first upload over a C3's or S3's own USB
  port is answered; small file system areas on a Pico save programs again; TLS is refused rather
  than started with too little C stack. ESP32 core 3.2.1 is the oldest supported
- Releases get their firmware files only after every test has passed
- The uploader sends a program again, up to three times, when a byte got lost on the way
- After each program the runner stops its PWM and gives back I2C, SPI and LED strip channels, whose
  memory stayed in the middle of the ESP32's largest block. Its own messages go to Wi-Fi uploaders too
- Firmware review of TLS and encoder counting (against the cores' and ESP-IDF's sources):
  connect timeouts now reach the TCP connect and the handshake on both cores (they were stuck at
  30 s / 5 s and 15 s); the Pico W starts SNTP when Wi-Fi connects and retries it, where one failed
  lookup used to stop every later TLS connect; long TLS writes are sent in full on older ESP32
  cores; the ESP32 no longer waits for a clock it does not use; the TLS memory check counts the
  largest free block and PSRAM; a Pico encoder starts at 0 on a reused state machine. CI pins the
  Arduino cores (ESP32 4.0.0, Pico 6.5.0) and also compiles on ESP32 core 3.3.13
- docs/hardware-checklist.md: one session with a board that tries everything in turn, with what
  to expect and what to send back; `examples/mcubench` measures a board's speed (a loop, calls,
  pin writes)
- Text on the SSD1306, SH1106 and MAX7219 covers printable ASCII and `°`, in the public-domain
  X11 misc-fixed 5x7 font (the one u8g2 offers as 5x7), instead of digits and a few symbols
- Display drivers: MAX7219/MAX7221 matrices (chained, with layouts for the common modules, pixels,
  text and scrolling in the 5x7 font) and 7-segment digits (`Max7219Digits`), TM1637 4-digit
  displays over two GPIO lines (`NoAck` when the chip stays silent), and the SH1106 1.3" OLED as a
  variant of `vein.Ssd1306` (`open_sh1106`)
- Drivers: HD44780 character LCDs (16x2, 20x4) on a PCF8574 backpack (`vein.Lcd`), the PCF8574
  expander itself (`pcf8574_write`/`read`, and `vein.Pcf8574Gpio` to use its pins as `vein.Gpio`),
  the DS3231 clock (`ds3231_read`/`set`, `DateTime`, lost-power flag, temperature).
  `examples/mcuclock` shows the time on an LCD; vein-sim gains `--ds3231` and `--lcd`
- Encoders counted in hardware where the board can: the pulse counter on the ESP32, S3 and C6, a
  PIO program on the Picos (A and B on neighbouring pins). `vein.QuadCounter`, which `vein.Board`
  provides; `Encoder.read()` and `wait(d)` take a counter and fall back to polling elsewhere, and
  `in_hardware()` says which. `examples/mcuknob` uses them, so a fast turn is not lost. ABI
  imports `encoder_open` and `encoder_count`; BoardSim and vein-sim count scripted edges
- `examples/mcuknob`: a rotary encoder turns a servo and dims an LED with it, and a click eases the
  servo back to the middle with `vein.Animation`; tested on `vein.BoardSim` and in the board tests
- TLS on boards with Wi-Fi (ESP32 with mbedTLS, Pico W with BearSSL): `vein.Tls.open` gives a
  connection for `Net.send/receive/close`; `Mqtt.connect_tls`, `connect_tls_with_will`,
  `connect_tls_login` (with `MqttLogin`, which plain MQTT gains too), `https_get`, `https_post`,
  `https_request`. A CA is required; `vein.ISRG_ROOT_X1` is Let's Encrypt's root. Two TLS
  connections at a time, SNTP for certificate dates on the Pico W. `examples/mcucloud` sends a
  BME280's readings to a cloud broker. On Linux `Tls` fails `Unsupported`. Not yet tried on a board
- A browser installer for ESP32 boards (`site/`, ESP Web Tools) and a workflow that publishes it
  on GitHub Pages with each release's firmware; it waits for Pages to be turned on
- Programs that use pins are a quarter of their size (blink 70 KB to 19 KB of WebAssembly, about
  100 KB less RAM on the board): `vein.Board` and `vein.Pca9685Pwm` kept their state behind a
  `Mutex`, whose wait path pulled std's whole thread pool in; atomics now. `tools/wasm-size.py`
  lists a program's functions by size and shows why one is included (`--why NAME`)
- `vein.Stepper` for step/dir drivers (A4988, DRV8825, TMC2208): AccelStepper's ramp (Austin's
  recurrence) in whole numbers, `run`, `run_to_position`, `stop` along the ramp, enable pin,
  homing with `set_position`; `vein.Encoder` for quadrature knobs with Buxton's full- and
  half-step tables, or every edge (`EncoderStep`)
- Without tail calls (ESP32, ESP32-S3, RP2040) wasm3 now bounces between operations through a
  dispatch loop (a trampoline), so the C stack grows with calls and loops alone:
  the MQTT example needs 19 KB instead of 133 KB, the weather station 22 KB instead of 103 KB, and
  every example's stack fits a plain ESP32. It costs speed: a tight loop runs at about a third of
  its speed with tail calls on the sim. `return_call` reuses the frame there too. The board tests
  check that programs behave exactly as on a sim with real tail calls (clang), and an independent
  review found no bug in it; it also added C stack checks to `call_ref` and `resume` (sim builds)
- docs/tutorial.md: from a bare board to your own tested program in ten minutes;
  `examples/mcutoggle`, a button that switches an LED, with its tests
- vein-sim models pull-ups: an input nothing drives reads high with a pull-up, low with a pull-down
- WS2812 strips on the Pico, Pico W and Pico 2 W, through a PIO state machine (the pico-examples
  program), on whichever PIO has room; the latch after a frame is now 300 us on every board, as
  newer WS2812B need
- Firmata: analog inputs (`vein.Adc` on `vein.Firmata`, resolution from the capability response)
  and SPI (`vein.FirmataSpi(cs, hz, mode)`, ConfigurableFirmata's SPI messages, 7-bit packed,
  long transfers split); `vein.FakeBoard` answers both. Not yet tried on a real board
- Servo and LED animation (`vein/animation.blood`): `vein.Animation` with keyframes, ten easings
  in whole numbers (sine from a table), several tracks at once, `show(t)` and `play(rate_hz)` on
  the clock; `vein.PwmLog` records PWM writes with their times for tests
- Expectation mocks (`vein/expect.blood`): `vein.I2cExpect` and `vein.SpiExpect` check a driver's
  transactions against a list, with readable mismatches from `done()`; BH1750 and MCP3008 tests
  use their datasheet sequences
- `vein.Pull` and `Gpio.input(line, pull)`: pull-up and pull-down on Linux (kernel bias flags),
  the board (firmware modes 2 and 3; boards without a pull-down report `Unsupported`), Firmata
  (pull-up only) and the simulators; `vein.Button` turns on the pull-up (pull-down when active-high)
- Fault injection: `I2cBench.fail_after`, `I2cBench.hold_bus`, `SpiBench.fail_after`,
  `SimControl.hold`, and on `BoardBench`: `fail_i2c_after`, `hold_i2c`, `fail_spi_after`,
  `fail_connects`, `drop_after_sent`; tests show the drivers and clients fail with the right error
- The board maps Arduino Wire status codes as `LinuxI2c` does: no acknowledge is `NoAck`, a
  timeout `Io { code: 110 }`
- The runner's built-in blink is rebuilt from the current library
- MQTT topics and HTTP bodies are read as text through std's ASCII check first; only non-ASCII
  text reaches std's full UTF-8 validator (55 KB of code a board would compile into RAM)
- Drivers: SHT31 and AHT20 (temperature and humidity, Sensirion CRC-8 checked), INA219 (current,
  power) and ADS1115 (16-bit ADC, single-ended and differential, gain and rate)
- Register helpers (`vein/registers.blood`): `RegField`, `read_field`, `write_field`, 16-bit
  big/little-endian reads and writes
- Test simulators for 16-bit-register and command-style I2C chips: `I2cWordSim`, `I2cCmdSim`
- docs/api.md: every public item with its signature and first doc line, generated by
  `tools/api-doc.sh` from the source; CI fails when it is out of date
- Home Assistant MQTT discovery (`vein/homeassistant.blood`): `HaDevice`, `HaSensor`,
  `ha_config_topic`, `ha_sensor_config`, `Mqtt.announce`; `Mqtt.connect_available` sets a last
  will ("offline", retained) and publishes "online"
- MQTT last will: `MqttWill`, `Mqtt.connect_with_will`; a refused MQTT connection is now closed
  instead of leaked
- `examples/mcunet` announces its sensors to Home Assistant; the fake broker in the board tests
  shows retained messages and wills
- Home Assistant JSON is built from `str` pieces, not bytes, so board programs no longer pull in
  std's UTF-8 validator (55 KB of code): the MQTT example went from 109 KB to 49 KB, and its heap
  in the sim from 583 KB to 277 KB. The board tests now fail if it grows past 64 KB
- Reading filters (`vein/filters.blood`): `MovingAverage`, `Median`, `Ema`, `Delta`, `Throttle` and
  `calibrate_linear`, on whole numbers
- `vein.Button` (`vein/button.blood`): debounce, click, double click, long press and release, as
  the OneButton library does; tested on the simulated board
- vein-runner compiles with the real ESP32 and Pico Arduino cores: wasm3 no longer forces tail
  calls on Xtensa and Cortex-M0+, whose GCC refuses them
- CI builds vein-runner with arduino-cli for ESP32, ESP32-S3, ESP32-C3, ESP32-C6, Pico, Pico W and
  Pico 2 W, and keeps the firmware files. On ESP32 boards the runner needs the "Huge APP"
  partition scheme: with Wi-Fi it is 1.25-1.28 MB, over the default's 1.25 MB
- The runner logs free memory when a program starts, the lowest point while it ran, a warning
  under 16 KB, and on ESP32 how much C stack programs have used
- Docs: boards, memory per program and C stack with and without tail calls, measured by the board
  tests on a sim built each way
- vein-runner 0.3.0: each program runs on a C stack of its own, sized for the board (a FreeRTOS
  task on ESP32, a stack switch on RP2040 and RP2350): 64 KB on an ESP32 with PSRAM and on a
  Pico 2, 40 KB elsewhere. The loop task keeps 12 KB instead of 48
- wasm3 knows where that stack ends and checks it at calls, loops and before compiling a function:
  a program that needs more stops with "out of C stack", as stress programs in the board tests
  show, with a margin below for what runs between checks (a quarter of the stack, at most 16 KB).
  Past it, the ESP32's canary and, on a Pico 2, MSPLIM stop the board, while an RP2040 has no
  guard (from an independent review of 0.3.0)
- A full wasm3 operand stack is reported as such ("out of wasm3 stack"), not as the C stack
- Deep sleep: `vein.board_deep_sleep(d)` powers an ESP32 down and runs the saved program again on
  waking (a Pico waits and restarts, saving no power yet); `vein.board_woke_from_sleep()`; no
  1.5 s upload window after waking. ABI imports `deep_sleep` and `wake_reason`; vein-sim `--woke`
- The runner closes the TCP connections a program left open, so the next one has the whole pool
- If the program's task cannot start, the runner says so instead of running it on its 12 KB
  loop stack
- On an ESP32 with PSRAM, wasm3's heap goes to PSRAM
- On ESP32, uploaded programs are kept in the flash partition after the app and run from there,
  mapped, taking no RAM; Wi-Fi settings move to NVS
- After a crash, the runner does not start the program again by itself (no crash-restart loop)
- `tools/mcu scan` lists boards on the network: they announce `_vein._tcp` over mDNS (ESP32 and
  now Pico W), named `vein-xxxxxx` after their MAC address
- `tools/mcu monitor PORT` (uploader `--monitor`): only show what a board prints
- CI attaches the runner for each board to a published release (`vein-runner-<board>.bin` to write
  at 0x0, `.uf2` for Picos); docs say how to flash them without the Arduino IDE

## 0.1.0 (2026-12-24)

- `tools/mcu`: `build`, `run` (build, upload, show the board's console), `watch` (again on every
  save) and `sim` (the simulated board)
- vein-sim on a pseudo-terminal behaves like vein-runner: real time, log on the port, new uploads
  while a program runs
- The uploader no longer drops the board's first lines after an upload
- Wi-Fi on ESP32, Pico W and Pico 2 W: `tools/mcu wifi PORT SSID PASSWORD` once, then uploads and
  `watch` over the network (`tcp:vein-xxxxxx.local`, port 4242), with the board's log
- `vein.Net` (TCP) with `vein.HostNet` on computers and `vein.Board` on the board; `vein.Tcp` is
  a `vein.Wire` over TCP
- MQTT 3.1.1 client (`vein.Mqtt`: connect, publish, subscribe, poll, ping, QoS 0) and HTTP/1.0
  (`vein.http_get`, `vein.http_post`); no TLS yet
- Devices with microsecond timing, timed by the firmware: `vein.Pulse` and HC-SR04
  (`vein.hcsr04_mm`), DHT11/DHT22 (`vein.dht_read`), DS18B20 on 1-Wire (`vein.ds18b20_read`),
  WS2812 strips (`vein.Strip`, ESP32)
- Drivers: MPU6050, BH1750, PCA9685 (also as `vein.Pca9685Pwm`, a `vein.Pwm` with 16 channels)
- New errors `NoNetwork`, `UnknownHost`, `Unsupported`
- vein-runner 0.2.0, ABI 2. A program that needs a function the runner lacks is refused when it
  loads, with the function's name, instead of trapping when it first calls it
- vein-runner includes wasm3 by its folder, as an Arduino build of the sketch needs
- vein-sim: `--pulse`, `--dht`, `--ds18b20`, LED strips, real TCP connections (`--connect-to`,
  `--offline`), uploads over TCP (`--tcp PORT`), Wi-Fi settings
- Examples: `mcuparking` (HC-SR04 and a WS2812 bar), `mcunet` (BME280 readings to MQTT)
- `firmware/host-test/fake_broker.py`: the board tests publish to a broker on the CI machine

- Blood programs on the microcontroller itself: `firmware/vein-runner`, an Arduino firmware with
  wasm3 inside, runs Blood programs built to WebAssembly on an ESP32 or a Raspberry Pi Pico
- `vein.Board`, `vein.BoardSpi`, `vein.BoardClock`: Gpio, Pwm, I2c, Spi, Adc and `std.sys.Clock`
  over the firmware's imports (`vein.BoardSys`, `vein.BoardImports`); `vein.BoardSim` for tests
- `vein.Adc` service; `vein.board_log`, `vein.board_led`
- `tools/build-mcu.sh`: builds a program for the board (no SIMD, 32 KiB stack, size-optimised)
- `tools/upload`: sends a program to the board over USB, checked with CRC-32, without reflashing
- `firmware/host-test`: vein-sim runs the board programs on wasm3 and a simulated board in CI
- Examples: `mcublink` (the runner's built-in program), `mculamp`, `mcuweather`
- docs/microcontrollers.md
- `vein.Spi` service with `vein.LinuxSpi` (mode, speed) and `vein.SpiSim`
- SSD1306 OLED driver with Vein's own 5x7 font; MCP3008 ADC driver
- `I2cBench.writes_to` shows every write a simulated device received
- `weather` can show its readings on an SSD1306 (`oled`)
- I2C over Firmata: `vein.Firmata` now provides `vein.I2c`; `FakeBoard` simulates I2C devices
- BME280 and BMP280 driver (`vein.Bme280`), with Bosch's integer compensation
- New error `WrongChip`; `vein.io_code` turns a file error into its errno
- Examples: `weather`; `blink` also runs on an ESP32; `lamp` says what it does
- ESP32 examples default to 57600 baud, the ConfigurableFirmata sketch's speed (`vein.baud_or_default`)
- docs/first-run.md: wiring and commands for the first run on an ESP32 or a Pi 5
- `vein.Gpio` service: `set`, `get`, `wait_edge`
- `vein.Sim`: in-memory pins with a timestamped write log and queued edges
- `vein.Linux`: Raspberry Pi pins through the Linux GPIO character device (uAPI v2); finds the
  header chip by label
- `vein.Pwm` service with `vein.PwmSysfs`, `vein.PwmSim`, `servo_angle` and `brightness`
- `vein.Firmata`: pins, PWM and servos on ConfigurableFirmata boards over any `vein.Wire`
- `vein.Serial`: raw 8N1 serial ports at any baud through termios2
- `vein.FakeBoard`: a Firmata board in memory for tests
- `vein.I2c` service with `vein.LinuxI2c` (I2C_RDWR, repeated starts), `vein.I2cSim`, register
  helpers and `scan`; new errors `BadAddr` and `NoAck`
- Full-duplex SPI through a header-free C shim
- Examples: `blink`, `lamp` (Pi and ESP32)
