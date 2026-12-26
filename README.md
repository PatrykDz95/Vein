# Vein

**Connect a sensor, write a few lines of [Blood](https://github.com/anomalyco/blood), see it in
Home Assistant.**

Vein is a hardware library for Blood: GPIO, PWM, I2C, SPI and ADC, drivers for 20 sensors, displays and
other parts, MQTT and Home Assistant. The same code runs **on an ESP32 or a Raspberry Pi Pico by
itself**, on a Raspberry Pi, and in tests **with no hardware at all**.

> **Status: pre-alpha, and not yet run on real hardware.** CI runs the real firmware on an emulated
> ESP32, ESP32-C3 and Raspberry Pi Pico, and the Raspberry Pi side on an emulated Pi 3 and Pi 4. Have a
> board and four minutes? [tools/board-test](tools/board-test/README.txt) tries yours. Blood itself is
> pre-alpha and changes every few days; this repo pins Blood 0.0.22.

## A thermometer in Home Assistant

```blood
const BROKER: str = "192.168.1.10"
const DEVICE: vein.HaDevice = vein.HaDevice { id: "balcony", name: "Balcony", model: "BME280", sw_version: "1" }
const TEMPERATURE: vein.HaSensor = vein.HaSensor {
    object_id: "temperature", name: "Temperature", device_class: "temperature", unit: "°C",
    state_topic: "balcony/temperature", value_template: "", state_class: "measurement",
}

pub fn station(readings: u32) needs { vein.I2c, vein.Net, std.sys.Clock } fails { vein.Error } {
    let sensor = vein.Bme280.open(0x76)?
    let mqtt = vein.Mqtt.connect_available(BROKER, 1883, "balcony", 60, "balcony/status")?
    mqtt.announce("homeassistant", DEVICE, TEMPERATURE, "balcony/status")?
    for _ in 0..readings {
        let t: str = vein.fixed(sensor.read()?.centi_celsius, 100, 2)   // "21.50"
        mqtt.publish("balcony/temperature", t, false)?
        std.sys.Clock.sleep(std.time.seconds(10))
        mqtt.ping()?
    }
}
```

That is [examples/mcubalcony](examples/mcubalcony/main.blood), less the few lines that start it. Put your
broker's address in and send it to a board that has [vein-runner](#blood-on-a-microcontroller) on it:

```sh
tools/mcu wifi /dev/ttyUSB0 MyWifi password      # once
tools/mcu run examples/mcubalcony /dev/ttyUSB0
```

With Home Assistant's MQTT integration on, "Balcony" turns up under its devices by itself, and shows
as unavailable when the board loses power. (Tried with Home Assistant 2026.12 and an emulated ESP32.)

## Tested before it touches a board

In Blood, hardware is a service: `provide` picks the backend, and your logic never knows which one it
got.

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

// Raspberry Pi:          provide { std.sys.Host, vein.GpioSys, vein.Linux } { ... }
// On the ESP32 itself:   provide { std.Unsafe, vein.BoardSys, vein.BoardImports, vein.BoardClock, vein.Board } { ... }
// ESP32 over USB:        provide { std.sys.Host, vein.SerialSys, vein.Serial("/dev/ttyUSB0", 57600), vein.Firmata } { ... }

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

## Blood on a microcontroller

**vein-runner** is a small Arduino firmware that runs Blood programs compiled to WebAssembly, with
[wasm3](https://github.com/wasm3/wasm3): flash it once, then send new programs over USB or Wi-Fi in a
couple of seconds, without reflashing.

That is slower than native code and takes more RAM. In return one program runs on every board below,
uploading needs no ESP32 or Pico toolchain, and a program that fails stops by itself while the board
goes on listening for the next. If you need native speed on an ESP32-C6, look at
[blood-esp](https://github.com/nskier/blood-esp), which compiles Blood for that chip directly.

```sh
tools/mcu run examples/mcuweather /dev/ttyUSB0      # build, upload, show what the board prints
tools/mcu watch examples/mcuweather /dev/ttyUSB0    # and again on every save
tools/mcu sim examples/mculamp -- --at 1500:17=1    # no board yet: a simulated one

tools/mcu wifi /dev/ttyUSB0 MyWifi password         # once: the board joins your Wi-Fi
tools/mcu run examples/mcunet tcp:vein-a1b2c3.local # from then on, no cable (tools/mcu scan)
```

On the simulated board in CI, with the BMP280 datasheet's example sensor values:

```
[    0.000s] log: weather: BME280 and display found
[    0.010s] log: 25.08 °C, 1006.53 hPa, 54.9 %
```

Best fit: an ESP32-C3 or C6, a Pico 2 W, or an ESP32 or ESP32-S3 with PSRAM; a plain ESP32 runs
the examples too, MQTT over TLS included. (All of that on emulated and simulated boards so far, not
yet on one on a desk.) Boards, memory figures, the program template and the design choices behind it:
[docs/microcontrollers.md](docs/microcontrollers.md).

New to it? [docs/tutorial.md](docs/tutorial.md) goes from a bare board to your own tested program
(a button that switches an LED) in about ten minutes. [tools/board-test](tools/board-test/README.txt)
flashes an ESP32 or a Pico, checks it and writes a report to send;
[tools/pi-check](tools/pi-check/pi_test.sh) does the same for a Raspberry Pi. With an hour,
[docs/hardware-checklist.md](docs/hardware-checklist.md) tries everything in turn.

## What's in it

| Service | Raspberry Pi | Microcontroller, standalone | Board over USB (Firmata) | Tests |
| --- | --- | --- | --- | --- |
| `vein.Gpio`: `set`, `get`, `wait_edge`, `input` with a pull-up or pull-down | `vein.Linux` (GPIO character device, uAPI v2) | `vein.Board` | `vein.Firmata` | `vein.Sim`, `vein.BoardSim` |
| `vein.Pwm`: `start`, `stop`, plus `servo_angle`, `brightness` | `vein.PwmSysfs("/sys/class/pwm/pwmchipN")` | `vein.Board` | `vein.Firmata` | `vein.PwmSim`, `vein.BoardSim` |
| `vein.I2c`: `write`, `read`, `write_read`, plus `read_reg`, `write_reg`, `read_regs`, `scan` | `vein.LinuxI2c("/dev/i2c-1")` | `vein.Board` | `vein.Firmata` | `vein.I2cSim`, `vein.BoardSim` |
| `vein.Spi`: `transfer` (full duplex) | `vein.LinuxSpi("/dev/spidev0.0", hz, mode)` | `vein.BoardSpi(cs, hz, mode)` | `vein.FirmataSpi(cs, hz, mode)` | `vein.SpiSim`, `vein.BoardSim` |
| `vein.Adc`: `sample`, `bits` | (use an MCP3008) | `vein.Board` | `vein.Firmata` | `vein.BoardSim` |
| `vein.Pulse`, `vein.Dht`, `vein.LedStrip`, `vein.OneWire`: devices with microsecond timing | (Linux can't time them) | `vein.Board` | | `vein.BoardSim` |
| `vein.Net`: TCP `connect`, `send`, `receive`, `close` | `vein.HostNet` (any computer) | `vein.Board` (Wi-Fi) | | `vein.BoardSim` |
| `vein.Wire`: the byte stream to a board | `vein.Serial(path, baud)` (termios2, any baud), `vein.Tcp(host, port)` | | | `vein.FakeBoard` |

An I2C register read is one transaction with a repeated start, as sensors expect:

```blood
provide { std.sys.Host, vein.I2cSys, vein.LinuxI2c("/dev/i2c-1") } {
    let id = vein.read_reg(0x76, 0xD0)?    // BME280 answers 0x60
}
```

### Drivers

- **BME280 / BMP280** (temperature, pressure, humidity): `vein.Bme280.open(0x76)?.read()?`. The
  compensation is Bosch's integer code, checked against its reference output.
- **SSD1306** 128x64 OLED over I2C: pixels, text in the public-domain X11 5x7 font (printable
  ASCII and `°`, any size), `show_reading` for a BME280 reading.
- **MCP3008** 8-channel 10-bit ADC over SPI: `vein.mcp3008_read(channel)?`.
- **MPU6050** accelerometer and gyroscope: `vein.mpu6050_read(0x68)?`.
- **BH1750** light sensor: `vein.bh1750_lux(0x23)?`.
- **SHT31** and **AHT20** temperature and humidity: `vein.sht31_read(0x44)?`, `vein.aht20_read(0x38)?`
  (CRC-checked, hundredths of a °C and %).
- **INA219** current and power: `vein.Ina219.open(0x40, shunt_mohm, max_ma)?.read()?` gives mV, µV,
  mA and mW.
- **ADS1115** 16-bit ADC: `vein.ads1115_read_uv(0x48, .Single0, .Fs2048mv, .Sps128)?`.
- **SH1106** 1.3" OLED: `vein.Ssd1306.open_sh1106(0x3C)?`, with the same drawing and text.
- **MAX7219** LED matrices (8x8, chained 4-in-1 modules) and 8-digit 7-segment modules over SPI:
  `vein.Max7219.open(4)?` with pixels, rows and a text scroller, `vein.Max7219Digits.open(1)?`
  for numbers.
- **TM1637** 4-digit display: `let t = vein.Tm1637.new(clk, dio)`, then `t.show_number(1234, false)?`,
  colon and brightness.
- **LCD 1602 / 2004** (HD44780 on a PCF8574 I2C backpack): `vein.Lcd.open(0x27, 16, 2)?`, then
  `print`, `print_line`, `set_cursor`, `backlight`, `custom_char`.
- **PCF8574** 8-pin I/O expander: `vein.pcf8574_write`/`read`, or `provide { vein.Pcf8574Gpio(0x20) }`
  to use its pins as `vein.Gpio` lines 0-7 (a `vein.Button` on one works).
- **DS3231** real-time clock: `vein.ds3231_read(0x68)?.text()`, `vein.ds3231_set`, the lost-power
  flag and the chip's temperature.
- **PCA9685** 16-channel PWM: `vein.pca9685_set`, or `provide { vein.Pca9685Pwm(0x40) }` to drive
  16 servos or LEDs through the ordinary `vein.Pwm` service, from a Pi too.

On a microcontroller, with the firmware doing the microsecond-timed part:

- **HC-SR04** ultrasonic distance: `vein.hcsr04_mm(trig, echo)?`.
- **DHT11 / DHT22** temperature and humidity: `vein.dht_read(pin, .Dht22)?`.
- **DS18B20** waterproof thermometer on 1-Wire: `vein.ds18b20_read(pin)?` (hundredths of a °C).
- **WS2812 / NeoPixel** strips: `vein.Strip.new(pin, 30)`, `set`, `fill`, `brightness`, `show`
  (ESP32 through its RMT peripheral, Pico through a PIO state machine).

For readings and inputs, on any backend:

- **Filters** like ESPHome's, in whole numbers: `vein.MovingAverage`, `vein.Median` (drops spikes,
  such as an HC-SR04's stray echo), `vein.Ema`, `vein.Delta` (only real changes), `vein.Throttle`,
  and `vein.calibrate_linear` against readings from a trusted instrument.
- **Stepper motors** on step/dir drivers (A4988, DRV8825, TMC2208): `vein.Stepper.new(step, dir)`
  with AccelStepper's acceleration ramp in whole numbers, `move_to`, `run_to_position`, or `run()`
  in your own loop, and `stop()` that slows down along the ramp.
- **Rotary encoders** (KY-040 and the like): `vein.Encoder.new(a, b)`, then `read()` or `wait(d)`,
  which count in hardware on an ESP32, S3, C6 or Pico (the pulse counter, or PIO with A and B on
  neighbouring pins) and fall back to polling elsewhere, with Ben Buxton's state tables, which
  ignore contact bounce. `poll()` and `track(d)` always poll, needing only `vein.Gpio`.
- **Push buttons** like the OneButton library's: `vein.Button.new(pin)` debounces and tells a click
  from a double click and a long press (`b.next(timeout)?` or `b.poll()?`). It turns on the pin's
  pull-up, so a button between the pin and ground needs nothing else.

For movement, like Johnny-Five's animations: **`vein.Animation`** moves servos (tenths of a degree)
and LED brightness through keyframes with easing (`.Linear`, `.InOutQuad`, `.OutSine`, ...), several
tracks at once, played on the clock with `a.play(50)?`:

```blood
let a = vein.Animation.new()
a.track(.Servo(vein.Servo { channel: 0 }), [
    vein.Keyframe { at_ms: 0, value: 0, easing: .Linear },
    vein.Keyframe { at_ms: 1000, value: 1800, easing: .InOutQuad },   // 0° to 180° in a second
])
a.track(.Brightness(3), [
    vein.Keyframe { at_ms: 0, value: 0, easing: .Linear },
    vein.Keyframe { at_ms: 1000, value: 1000, easing: .OutSine },     // LED fades in alongside
])
a.play(50)?
```

A driver can be tested against the exact bytes from its datasheet: `vein.I2cExpect` and
`vein.SpiExpect` check every transaction in order, and `done()` says which one differed
("transaction 1: expected write [07] to 0x23, got write [01] to 0x23").

Tests can make the hardware misbehave, so error paths get tested too: an I2C device that stops
answering or a held bus, a failing SPI transfer, a busy GPIO line, a network that refuses to
connect or drops mid-message (`I2cBench.fail_after`, `BoardBench.drop_after_sent`, ...).

And for the network, over `vein.Net`: an **MQTT 3.1.1** client (`vein.Mqtt.connect`, `publish`,
`subscribe`, `poll`; QoS 0, last will) and **HTTP/1.0** `vein.http_get` and `vein.http_post`.
**Home Assistant** finds Vein sensors by itself: `m.announce(...)` publishes MQTT discovery
configs, and `vein.Mqtt.connect_available` keeps the device's online/offline state. On boards with
Wi-Fi they also go over **TLS**: `vein.Mqtt.connect_tls_login(...)` for a cloud broker such as
HiveMQ Cloud, `vein.https_get` and `vein.https_post`, each checked against a CA you pass
(`vein.ISRG_ROOT_X1` covers Let's Encrypt). On Linux, Blood has no TLS yet, so those fail
`Unsupported` there.

Writing a driver of your own: `vein.RegField` describes a field of bits in a register
(`read_field`, `write_field`), with 16-bit big- and little-endian helpers.

Every public function, type and service, with its signature: [docs/api.md](docs/api.md).

Also: a Firmata protocol parser and encoder (`vein.Parser`, `vein.encode`). SPI and I2C transfers
on Linux go through two small header-free C shims, because their kernel structs hold buffer
addresses.

## Use it

Add it to your app's `package.blood`. Blood makes every permission explicit, so the `Dep` lists
the services Vein uses (`.Clock`, `.Fs`, `.Env`) and allows its C calls:

```blood
Package {
    name: "app"
    entry: "app.main"
    deps: [Dep { name: "vein", source: .Git { url: "https://github.com/PatrykDz95/vein", tag: "v0.1.0", path: "vein" }, caps: [.Clock, .Fs, .Env, .Net], allow_ffi: true }]
}
```

Then `blood pkg lock`.

## Examples

```sh
blood test                    # about 300 tests, no hardware needed
firmware/host-test/run-tests.sh   # the board programs on wasm3 and a simulated board
firmware/emu-test/                # the real firmware on an emulated ESP32, ESP32-C3 and Pico

blood run blink.main          # Pi: blink an LED on GPIO 18
blood run lamp.main           # Pi: motion sensor on GPIO 17 lights GPIO 18 for 30 s
blood run weather.main        # Pi: print a BME280 reading every 2 s
blood run weather.main -- pi oled             # and show it on an SSD1306
blood run lamp.main -- esp32 /dev/ttyUSB0     # the lamp on an ESP32 driven over USB

tools/mcu run examples/mculamp /dev/ttyUSB0      # the lamp on the ESP32 itself
tools/mcu run examples/mcuparking /dev/ttyUSB0   # HC-SR04 parking sensor with a WS2812 bar
tools/mcu run examples/mcubalcony /dev/ttyUSB0   # the thermometer above
tools/mcu run examples/mcunet /dev/ttyUSB0       # BME280 readings to an MQTT broker over Wi-Fi
tools/mcu run examples/mcucloud /dev/ttyUSB0     # the same to a cloud broker over TLS
tools/mcu run examples/mcutoggle /dev/ttyUSB0    # a button switches the LED (the tutorial's)
tools/mcu run examples/mcuknob /dev/ttyUSB0      # a rotary encoder turns a servo; click to recenter
tools/mcu run examples/mcuclock /dev/ttyUSB0     # a DS3231's date and time on a 16x2 LCD
tools/mcu run examples/mcubench /dev/ttyUSB0     # how fast Blood runs on this board
```

## Raspberry Pi

- 64-bit Raspberry Pi OS, Bookworm (12) or newer. Blood builds for `linux-arm64` only.
- Blood's default builds need Armv8.2, which means a Pi 5; on a Pi 4 or older they stop with
  "Illegal instruction". Build for those on a Linux PC and copy the program over:

  ```sh
  sudo apt install clang lld gcc-aarch64-linux-gnu
  BLOOD_CPU=generic blood build blink.main --target aarch64-linux-gnu -o blink
  scp blink pi@raspberrypi.local:
  ```

- The header chip is found by its label (`pinctrl-rp1` on a Pi 5, `pinctrl-bcm2711` on a Pi 4),
  never by number, because the number changed between Pi 5 kernels. `VEIN_GPIOCHIP=/dev/gpiochipN`
  overrides it.
- Your user needs to be in the `gpio` group. Hardware PWM needs `dtoverlay=pwm-2chan`.
- SPI needs `dtparam=spi=on` and the `spi` group; CE0 is `/dev/spidev0.0`. One transfer moves at
  most 4096 bytes.
- I2C needs `dtparam=i2c_arm=on` and the `i2c` group; the header's SDA/SCL (GPIO 2 and 3) are
  `/dev/i2c-1`.

`tools/pi-test/run.sh` boots Ubuntu's Raspberry Pi kernel on an emulated Pi 3 and Pi 4 and checks
all of this against its real drivers; CI does it on every push. A Pi 5 cannot be emulated yet.

## A board over USB (Firmata)

The other way to use an ESP32 or an Arduino: the board runs the stock ConfigurableFirmata firmware
and your Blood program runs on the computer it is plugged into, driving the board's pins over USB.
Useful when the computer has to be there anyway.

Flash ConfigurableFirmata: in the Arduino IDE, install the ConfigurableFirmata library and upload
its `ConfigurableFirmata` example. The examples talk at 57600 baud, the sketch's speed; if yours
calls `Firmata.begin` with another, pass it after the port: `-- esp32 /dev/ttyUSB0 115200`.
ConfigurableFirmata leaves its servo module out on ESP32, so `servo_angle` needs another board.
Step by step, with wiring: [docs/first-run.md](docs/first-run.md). Edges are detected on the host
from the board's reports, so expect a few milliseconds of latency. I2C uses the board's default
pins (GPIO 21 SDA, GPIO 22 SCL on an ESP32). Firmata does not report a missing device on writes,
only on reads.

Analog inputs go through `vein.Adc` (`sample(pin)` gives the board's latest report, at the
resolution the board announces), and SPI through `provide { vein.FirmataSpi(cs, hz, mode) }`, which
needs ConfigurableFirmata's SPI module. Both follow the Firmata protocol documents and pass against
the fake board, but have not met a real board yet.

## Roadmap

- [ ] First run on real hardware: ESP32 with vein-runner, Raspberry Pi 5
- [x] I2C and SPI services, BME280, SSD1306 and MCP3008 drivers
- [x] Blood programs running on the microcontroller itself (vein-runner, wasm3)
- [x] Uploads over Wi-Fi to an ESP32 (and a Pico W)
- [x] HC-SR04, DHT, DS18B20, WS2812, MPU6050, BH1750, PCA9685; MQTT and HTTP clients
- [x] TLS for MQTT and HTTP (boards with Wi-Fi; untested on hardware)
- [ ] VL53L0X distance sensor (its setup is undocumented ST code; wants a board to test on)
- [ ] A faster runner for the ESP32 (WAMR with ahead-of-time compilation)
- [ ] Release builds translated to C (wasm2c): native speed, flashed like any firmware
- [x] SPI and ADC over Firmata (untested on hardware)
- [x] Fault injection in the simulators: busy lines, missing I2C ACKs, dropped connections

## License

MIT. vein-runner carries wasm3 (MIT) in `firmware/vein-runner/src/wasm3`.
