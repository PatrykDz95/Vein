# Vein

Hardware for [Blood](https://github.com/anomalyco/blood): GPIO, PWM, I2C, SPI and serial on a Raspberry Pi,
on an ESP32 or Arduino through Firmata, and on an in-memory simulator in tests. **The same code
runs on all three.** In Blood, hardware is a service, so `provide` picks the backend and your
logic never knows which one it got.

> **Status: pre-alpha.** Everything below passes its tests against the simulator, a fake Firmata
> board and the kernel's ABI, but has not yet run on real hardware. The first run on a Pi is next.
> Blood itself is pre-alpha and changes every few days; this repo pins Blood 0.0.22.

## The idea in one test

```blood
// Your logic: it doesn't know whether it runs on a Pi, an ESP32 or a simulator.
pub fn lamp_step(pir: u32, led: u32, hold: std.time.Duration) -> bool
    needs { vein.Gpio, std.sys.Clock } fails { vein.Error } {
    if !vein.Gpio.get(pir)? { return false }
    vein.Gpio.set(led, true)?
    std.sys.Clock.sleep(hold)
    vein.Gpio.set(led, false)?
    true
}

// Raspberry Pi:   provide { std.sys.Host, vein.GpioSys, vein.Linux } { ... }
// ESP32 over USB: provide { std.sys.Host, vein.SerialSys, vein.Serial("/dev/ttyUSB0", 115200), vein.Firmata } { ... }

test "the light stays on exactly 30 s of virtual time" {
    provide { vein.Sim, std.sys.Clock.Test } {
        vein.SimControl.drive(17, true)
        assert lamp_step(17, 18, std.time.seconds(30))?
        let h = vein.SimControl.history()
        assert h[1].at_ns - h[0].at_ns == std.time.seconds(30).ns.to_u64()
    }
}
```

That test checks a 30-second timing and finishes in milliseconds, because `std.sys.Clock.Test`
only moves when the code sleeps.

## What's in it

| Service | Raspberry Pi | ESP32 / Arduino (Firmata) | Tests |
| --- | --- | --- | --- |
| `vein.Gpio`: `set`, `get`, `wait_edge` | `vein.Linux` (GPIO character device, uAPI v2) | `vein.Firmata` | `vein.Sim` + `vein.SimControl` |
| `vein.Pwm`: `start`, `stop`, plus `servo_angle`, `brightness` | `vein.PwmSysfs("/sys/class/pwm/pwmchipN")` | `vein.Firmata` (a 20 ms period becomes servo mode) | `vein.PwmSim` + `vein.PwmProbe` |
| `vein.I2c`: `write`, `read`, `write_read`, plus `read_reg`, `write_reg`, `read_regs`, `scan` | `vein.LinuxI2c("/dev/i2c-1")` | `vein.Firmata` | `vein.I2cSim` + `vein.I2cBench` (register-map devices) |
| `vein.Spi`: `transfer` (full duplex) | `vein.LinuxSpi("/dev/spidev0.0", hz, mode)` | not yet | `vein.SpiSim` + `vein.SpiBench` |
| `vein.Wire`: the byte stream to a board | `vein.Serial(path, baud)` (termios2, any baud) | | `vein.FakeBoard` + `vein.BoardProbe` |

An I2C register read is one transaction with a repeated start, as sensors expect:

```blood
provide { std.sys.Host, vein.I2cSys, vein.LinuxI2c("/dev/i2c-1") } {
    let id = vein.read_reg(0x76, 0xD0)?    // BME280 answers 0x60
}
```

### Drivers

- **BME280 / BMP280** (temperature, pressure, humidity): `vein.Bme280.open(0x76)?.read()?`. The
  compensation is Bosch's integer code, checked against its reference output.
- **SSD1306** 128x64 OLED over I2C: pixels, text with Vein's own 5x7 font (digits and the symbols
  a readout needs), `show_reading` for a BME280 reading.
- **MCP3008** 8-channel 10-bit ADC over SPI: `vein.mcp3008_read(channel)?`.

Also: a Firmata protocol parser and encoder (`vein.Parser`, `vein.encode`). SPI and I2C transfers
go through two small header-free C shims, because their kernel structs hold buffer addresses.

## Use it

Add it to your app's `package.blood`. Blood makes every permission explicit, so the `Dep` lists
the services Vein uses (`.Clock`, `.Fs`, `.Env`) and allows its C calls (`ioctl`, `read`,
`write`, `poll`, `close`, and the SPI shim):

```blood
Package {
    name: "app"
    entry: "app.main"
    deps: [Dep { name: "vein", source: .Git { url: "https://github.com/PatrykDz95/vein", tag: "v0.1.0", path: "vein" }, caps: [.Clock, .Fs, .Env], allow_ffi: true }]
}
```

Then `blood pkg lock`.

## Examples

```sh
blood test                    # 64 tests, no hardware needed
blood run blink.main          # Pi: blink an LED on GPIO 18
blood run lamp.main           # Pi: motion sensor on GPIO 17 lights GPIO 18 for 30 s
blood run lamp.main -- esp32 /dev/ttyUSB0   # the same lamp on an ESP32
blood run weather.main        # Pi: print a BME280 reading every 2 s
blood run weather.main -- esp32 /dev/ttyUSB0
blood run weather.main -- pi oled             # and show it on an SSD1306
```

## Raspberry Pi

- 64-bit Raspberry Pi OS. Blood builds for `linux-arm64` only.
- Blood's default builds need Armv8.2, which means a Pi 5. For a Pi 4 or older, build on a PC
  with `BLOOD_CPU=generic` and copy the binary over.
- The header chip is found by its label (`pinctrl-rp1` on a Pi 5, `pinctrl-bcm2711` on a Pi 4),
  never by number, because the number changed between Pi 5 kernels. `VEIN_GPIOCHIP=/dev/gpiochipN`
  overrides it.
- Your user needs to be in the `gpio` group. Hardware PWM needs `dtoverlay=pwm-2chan`.
- SPI needs `dtparam=spi=on` and the `spi` group; CE0 is `/dev/spidev0.0`.
- I2C needs `dtparam=i2c_arm=on` and the `i2c` group; the header's SDA/SCL (GPIO 2 and 3) are
  `/dev/i2c-1`.

## ESP32 and Arduino

Blood does not compile for microcontrollers, so the board runs the stock ConfigurableFirmata
firmware and your Blood program runs on the computer it is plugged into, driving the board's pins
over USB.

Flash ConfigurableFirmata: in the Arduino IDE, install the ConfigurableFirmata library and upload
its `ConfigurableFirmata` example. The examples talk at 57600 baud, the sketch's speed; if yours
calls `Firmata.begin` with another, pass it after the port: `-- esp32 /dev/ttyUSB0 115200`.
ConfigurableFirmata leaves its servo module out on ESP32, so `servo_angle` needs another board.
Step by step, with wiring: [docs/first-run.md](docs/first-run.md). Edges are detected on the host from the
board's reports, so expect a few milliseconds of latency. I2C uses the board's default pins (GPIO 21
SDA, GPIO 22 SCL on an ESP32). Firmata does not report a missing device on writes, only on reads.

## Roadmap

- [ ] First run on a real Raspberry Pi 5
- [x] I2C service: Linux `i2c-dev`, Firmata and simulator
- [x] BME280 driver
- [x] SPI service (Linux, simulator), SSD1306 and MCP3008 drivers
- [ ] SPI over Firmata
- [ ] SPI service on top of the shim
- [ ] Firmata over Wi-Fi (TCP)
- [ ] Fault injection in the simulator: busy lines, missing I2C ACKs, dropped connections

## License

MIT
