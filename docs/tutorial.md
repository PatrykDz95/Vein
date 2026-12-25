# Your first Vein project in 10 minutes

You will flash an ESP32 (or a Pico W, or an ESP32-C3), run a Blood program on it, change the program
and see the change land in about two seconds, then write a program of your own: a push button that
switches an LED. You will test it on your computer first, with no board at all.

> **Status: pre-alpha.** Every step below runs in CI against a simulated board, and the real
> firmware runs there on an emulated ESP32, ESP32-C3 and Pico. Nothing has run on a physical board
> yet. If a step fails on
> yours, open an issue with what your terminal printed: that is exactly the report we need.

## What you need

- A Linux computer. macOS is not supported yet: the serial port code uses Linux's termios2.
- One board: an ESP32 dev board (ESP32-DevKitC or similar), an ESP32-C3 or C6 board, or a
  Raspberry Pi Pico W or Pico 2 W. The C3, C6 and Pico 2 W run larger programs most easily; see the
  [boards table](microcontrollers.md#boards).
- A USB cable that carries data, not only power.
- A push button and two jumper wires (a breadboard helps).
- The board's built-in LED. If your board has none, or only an RGB LED (some ESP32-C3 and S3
  boards), add an LED and a 220 Ω resistor on GPIO 2.
- Optional, for later: a BME280 sensor, to run `examples/mcuweather` and `examples/mcunet`.

## 1. Install Blood and Vein (2 minutes)

```sh
curl -fsSLO https://github.com/anomalyco/blood/raw/HEAD/tools/install/install.sh
sh install.sh --version 0.0.22
export PATH="$HOME/.blood/bin:$PATH"
sudo apt install clang lld          # Blood builds with Clang 16 or newer; lld for wasm-ld
git clone https://github.com/PatrykDz95/vein && cd vein
blood test
```

`blood test` ends with `passed=… failed=0`. Let your user open serial ports, then log out and
back in:

```sh
sudo usermod -aG dialout "$USER"
```

## 2. Flash vein-runner (3 minutes, once)

vein-runner is the firmware that runs your Blood programs on the board. You flash it once; after
that you only upload programs.

Download the file for your board from the latest release on GitHub (Releases, then Assets):

| Board | File |
| --- | --- |
| ESP32 | `vein-runner-esp32.bin` |
| ESP32-S3 with octal PSRAM (N8R8, N16R8) | `vein-runner-esp32s3-psram.bin` |
| ESP32-C3 | `vein-runner-esp32c3.bin` |
| ESP32-C6 | `vein-runner-esp32c6.bin` |
| Pico | `vein-runner-pico.uf2` |
| Pico W | `vein-runner-picow.uf2` |
| Pico 2 W | `vein-runner-pico2w.uf2` |

An ESP32 `.bin` is the whole flash image, written at address 0:

```sh
pip install esptool
esptool.py write_flash 0x0 vein-runner-esp32.bin
```

For a Pico, hold BOOTSEL while you plug it in, then copy the `.uf2` file onto the drive that
appears. The board restarts by itself.

No release file for your board, or want to build it yourself? Use the Arduino IDE, as in
[microcontrollers.md, step 1](microcontrollers.md#1-flash-vein-runner-once). On an ESP32, do not
skip the "Huge APP" partition scheme.

Check it: open a serial monitor at 115200 baud (or go straight on to step 3, which shows the same
output). You should see `vein-runner 0.3.0 ready: ABI 2, ...`, and the built-in LED blinks.

## 3. Run a program, then change it live (2 minutes)

Find the board's port: usually `/dev/ttyUSB0` for an ESP32, `/dev/ttyACM0` for a Pico or an
ESP32-C3 on its USB port (`ls /dev/ttyUSB* /dev/ttyACM*`). Then:

```sh
tools/mcu run examples/mcublink /dev/ttyUSB0
```

```
mcu: built mcublink (… bytes)
upload: … bytes sent, the board runs the new program
board: Hello from Blood! Blinking the LED on pin 2. ...
```

The LED blinks three times, then pauses. That is your first Blood program on the board. Press
Ctrl+C to stop watching the log; the board keeps the program and runs it on every start.

Now let the tool rebuild and upload on every save:

```sh
tools/mcu watch examples/mcublink /dev/ttyUSB0
```

Open `examples/mcublink/main.blood` in your editor. In `heartbeat`, change the pause
`std.time.millis(1400)` to `std.time.millis(300)` and save. Two or three seconds later the LED
blinks almost without a pause. Put it back (`git checkout examples/mcublink`) and press Ctrl+C.

## 4. Write your own: a button that switches the LED (3 minutes)

Wire a push button from **GPIO 4 to GND**. No resistor: the program turns on the pin's internal
pull-up. On a Pico, GPIO 4 is also the default I2C data pin, so pick another pin if you add a
sensor later.

Make a directory `examples/mytoggle` with two files. Every directory under `examples/` is part of
the workspace, so `vein` needs no version or address here.

`examples/mytoggle/package.blood`:

```blood
Package {
    name: "mytoggle"
    version: "0.1.0"
    ffi: Ffi { symbols: ["vein_main"] }
    deps: [Dep { name: "vein", caps: [.Clock, .Fs, .Env, .Net], allow_ffi: true }]
}
```

`examples/mytoggle/main.blood`:

```blood
namespace mytoggle

/// The button's pin: a push button from this GPIO to ground (the board's pull-up does the rest).
pub const BUTTON: u32 = 4

/// What the LED does next: a click flips it, a long press turns it off, anything else leaves it.
pub fn next_state(lit: bool, event: vein.ButtonEvent) -> bool {
    match event {
        .Click => !lit,
        .LongPress => false,
        _ => lit,
    }
}

/// Waits up to `timeout` for the button to do something, then sets the LED on `led`.
/// Returns whether the LED is lit now.
pub fn step(mut b: vein.Button, led: u32, lit: bool, timeout: std.time.Duration) -> bool needs { vein.Gpio, std.sys.Clock } fails { vein.Error } {
    let .Some(event) = b.next(timeout)? else { return lit }
    let now: bool = next_state(lit, event)
    vein.Gpio.set(led, now)?
    now
}

/// Switches the built-in LED (or GPIO 2) with the button, forever, saying so on the console.
pub fn run() needs { vein.Gpio, std.sys.Clock, vein.BoardHal } fails { vein.Error } {
    let led: u32 = vein.board_led() ?? 2
    let button: u32 = BUTTON
    vein.board_log("toggle: click the button on GPIO $button to switch the LED on pin $led")
    let b = vein.Button.new(button)
    let lit: bool = false
    vein.Gpio.set(led, false)?
    let running: bool = true
    loop {
        if !running { break }
        let was: bool = lit
        lit = step(mut b, led, lit, std.time.seconds(60))?
        if lit != was {
            if lit { vein.board_log("toggle: on") } else { vein.board_log("toggle: off") }
        }
    }
}

/// The firmware calls this after loading the program.
@export("vein_main")
pub fn vein_main() -> i32 {
    provide { std.Unsafe, vein.BoardSys, vein.BoardImports, vein.BoardClock, vein.Board } {
        try {
            run()?
            0i32
        } catch {
            e => {
                vein.board_log("toggle: $e")
                1i32
            },
        }
    }
}
```

What the pieces do:

- `needs { vein.Gpio, std.sys.Clock }` says what hardware a function uses. It does not say which
  board: `vein_main` provides the real one (`vein.Board`), and a test provides a simulated one.
- `vein.Button` debounces the contact and tells a click from a double click and a long press, the
  way the Arduino OneButton library does. A click is reported 400 ms after you let go, once it is
  clear no second click is coming.
- `?` passes a failure up. If a pin fails, `vein_main` prints the error and the program stops.
- The `running` flag is how the examples write a loop that never ends.

The finished program is also in the repo as `examples/mcutoggle`, if you'd rather read than type.

## 5. Test it without the board (1 minute)

Tests run on your computer against `vein.BoardSim`, a simulated board with its own clock. You
script what the button does and check what the program did to the LED.

`examples/mytoggle/main_tests.blood`:

```blood
namespace mytoggle

// The simulated board's clock is in microseconds. The button reads high when let go (pull-up)
// and low while pressed.

test "a click turns the LED on, and the next click turns it off" {
    provide { vein.BoardSim, vein.BoardClock, vein.Board } {
        vein.BoardBench.schedule(BUTTON, true, 0)
        vein.BoardBench.schedule(BUTTON, false, 100_000)     // pressed at 0.1 s
        vein.BoardBench.schedule(BUTTON, true, 200_000)      // let go at 0.2 s
        vein.BoardBench.schedule(BUTTON, false, 1_000_000)   // pressed again at 1 s
        vein.BoardBench.schedule(BUTTON, true, 1_100_000)
        let b = vein.Button.new(BUTTON)
        let lit: bool = step(mut b, 2, false, std.time.seconds(5))?
        assert lit && vein.BoardBench.level(2)
        lit = step(mut b, 2, lit, std.time.seconds(5))?
        assert !lit && !vein.BoardBench.level(2)
    }
}

test "only a click and a long press change the LED" {
    assert next_state(false, .Click)
    assert !next_state(true, .Click)
    assert !next_state(true, .LongPress)
    assert next_state(true, .DoubleClick)
    assert !next_state(false, .LongRelease)
}
```

```sh
blood test mytoggle
```

```
ok listed=0 picked=2 executed=2 passed=2 failed=0 skipped=0 refused=0
```

The simulated clock jumps ahead whenever the program sleeps, so these tests take milliseconds,
not the seconds they describe. Break something on purpose (make `.Click => lit`) and run it again
to see a test fail.

You can also run the whole program, compiled as it would be for the board, on vein-sim, the
runner's own code with a simulated board. `--at MS:PIN=LEVEL` scripts the button: pressed (low) at
1 s, let go 100 ms later. Until then the pull-up holds the line high, as on a real board:

```sh
tools/mcu sim examples/mytoggle -- --at 1000:4=0 --at 1100:4=1 --stop-after 3000
```

```
[    0.000s] log: toggle: click the button on GPIO 4 to switch the LED on pin 2
[    0.000s] GPIO 2 -> 0
[    1.500s] GPIO 2 -> 1
[    1.500s] log: toggle: on
```

Now put it on the board:

```sh
tools/mcu run examples/mytoggle /dev/ttyUSB0
```

Click the button: the LED goes on. Click again: off. Hold it for a second: off, whatever it was.

## 6. Without the cable: Wi-Fi (ESP32, ESP32-C3/C6, Pico W, Pico 2 W)

Give the board your network once, over USB. It saves it and connects on every start:

```sh
tools/mcu wifi /dev/ttyUSB0 MyWifi MyPassword
```

```
upload: Wi-Fi settings saved on the board; it is connecting
board: vein: wifi: connected, 192.168.1.57 (vein-a1b2c3.local), uploads on port 4242
```

Find it later with `tools/mcu scan` (it needs `avahi-browse`: `sudo apt install avahi-utils`),
which prints the target to use:

```sh
tools/mcu scan
tools/mcu watch examples/mytoggle tcp:vein-a1b2c3.local
```

Use the address (`tcp:192.168.1.57`) if `.local` names don't resolve on your computer. Uploads
over Wi-Fi are not authenticated: keep the board on a network you trust.

## Next

- [microcontrollers.md](microcontrollers.md): how programs run on the board, memory per board,
  deep sleep, sensors with microsecond timing.
- [The drivers](../README.md#drivers): BME280, SSD1306 displays, SHT31, INA219, servos, LED
  strips and more, each one function call away.
- [api.md](api.md): every public function, type and service, with its signature.
- `examples/mcunet`: a BME280 publishing to MQTT, announced to Home Assistant, which shows it as
  a device with three sensors and nothing to configure.
