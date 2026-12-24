# Changelog

## Unreleased

- Home Assistant MQTT discovery (`vein/homeassistant.blood`): `HaDevice`, `HaSensor`,
  `ha_config_topic`, `ha_sensor_config`, `Mqtt.announce`; `Mqtt.connect_available` sets a last
  will ("offline", retained) and publishes "online"
- MQTT last will: `MqttWill`, `Mqtt.connect_with_will`; a refused MQTT connection is now closed
  instead of leaked
- `examples/mcunet` announces its sensors to Home Assistant; the fake broker in the board tests
  shows retained messages and wills
- Home Assistant JSON is built from `str` pieces, not bytes, so board programs no longer pull in
  std's UTF-8 validator (55 KB of code): the MQTT example went from 109 KB to 49 KB, and its heap
  in the sim from 583 KB to 277 KB. The board tests now fail if it grows past 64 KB, and measure
  its C stack without tail calls (133 KB, so the runner gives PSRAM boards up to 192 KB)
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
- Docs: ESP32-C3/C6 and Pico 2 W are the best fit; on Xtensa and RP2040 programs need several
  times the C stack. The board tests measure it with a sim built without tail calls
- vein-runner 0.3.0: each program runs on a C stack of its own, sized for the board (a FreeRTOS
  task on ESP32, a stack switch on RP2040 and RP2350): up to 192 KB on an ESP32 with PSRAM, 40-96 KB
  without, 40 KB elsewhere. The loop task keeps 12 KB instead of 48
- wasm3 knows where that stack ends: a program that needs more stops with "out of C stack"
  instead of overwriting memory (tested in the board tests on a small stack)
- On an ESP32 with PSRAM, wasm3's heap goes to PSRAM
- On ESP32, uploaded programs are kept in the flash partition after the app and run from there,
  mapped, taking no RAM; Wi-Fi settings move to NVS. RP2040 keeps LittleFS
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
