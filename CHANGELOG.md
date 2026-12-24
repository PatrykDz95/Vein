# Changelog

## Unreleased

- `tools/mcu`: `build`, `run` (build, upload, show the board's console), `watch` (again on every
  save) and `sim` (the simulated board)
- vein-sim on a pseudo-terminal behaves like vein-runner: real time, log on the port, new uploads
  while a program runs
- The uploader no longer drops the board's first lines after an upload

## 0.1.0 (2026-12-24)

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
