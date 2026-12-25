# First run on real hardware

This guide drives an ESP32 over USB with Firmata, the quickest first test. To run Blood on the
ESP32 itself, without a computer, see [microcontrollers.md](microcontrollers.md).

Two ways to try Vein on real parts. **Start with the ESP32**: it works from any Linux computer,
and the board costs a few euros. The Raspberry Pi 5 way comes second.

Each step says what you should see. If something else happens, go to
[When it doesn't work](#when-it-doesnt-work).

## What you need

- A Linux computer (x86-64 or arm64). macOS is not supported yet: the serial port code uses
  Linux's termios2.
- An ESP32 dev board (ESP32-DevKitC, NodeMCU-32S or similar) and a USB cable that carries data.
- An LED and a 220–330 Ω resistor.
- An HC-SR501 motion sensor, or a push button and a 10 kΩ resistor.
- Optional: a BME280 breakout (temperature, pressure, humidity).
- A breadboard and jumper wires.

## 1. Install Blood and Vein

```sh
curl -fsSLO https://github.com/anomalyco/blood/raw/HEAD/tools/install/install.sh
sh install.sh --version 0.0.22
export PATH="$HOME/.blood/bin:$PATH"
git clone https://github.com/PatrykDz95/vein && cd vein
blood test
```

You should see `passed=… failed=0`. Building needs Clang 16 or newer (`sudo apt install clang`).

## 2. Flash ConfigurableFirmata on the ESP32

1. In Arduino IDE 2, open the Boards Manager and install **esp32 by Espressif Systems**.
2. Open the Library Manager and install **ConfigurableFirmata**.
3. Open *File → Examples → ConfigurableFirmata → ConfigurableFirmata*.
4. Near the top, check that `ENABLE_DIGITAL` and `ENABLE_I2C` are defined (they are by default).
   Find `Firmata.begin(…)` and note the number in it: that is the baud rate. Vein assumes 57600.
5. Choose board **ESP32 Dev Module** and your port, then **Upload**.
6. Close the Serial Monitor if it is open: only one program can hold the port.

## 3. Let your user open the port

```sh
ls /dev/ttyUSB* /dev/ttyACM*        # the ESP32 is usually /dev/ttyUSB0
sudo usermod -aG dialout "$USER"    # then log out and back in
```

## 4. Blink

Wire the LED: **GPIO 18 → resistor → LED long leg**, **LED short leg → GND**.

```sh
blood run blink.main -- esp32 /dev/ttyUSB0
```

The LED blinks ten times in five seconds. If your sketch uses another speed, add it:
`-- esp32 /dev/ttyUSB0 115200`.

## 5. The motion lamp

Add the sensor:

| HC-SR501 | ESP32 |
| --- | --- |
| VCC | 5V (VIN) |
| OUT | GPIO 17 |
| GND | GND |

The sensor's output is 3.3 V, which is safe for the ESP32. After power-up it needs up to a minute
to settle and may trigger on its own in that time.

No sensor? Use a button: one leg to **3V3**, the other to **GPIO 17**, and a 10 kΩ resistor from
GPIO 17 to **GND**.

```sh
blood run lamp.main -- esp32 /dev/ttyUSB0
```

You should see `lamp: waiting for motion on line 17, light on line 18`. Wave a hand: the LED stays
on for 30 seconds, then the program prints `lamp: motion, the light was on for 30 s`.
Stop it with Ctrl+C.

## 6. The weather sensor (optional)

| BME280 | ESP32 |
| --- | --- |
| VIN | 3V3 |
| GND | GND |
| SDA | GPIO 21 |
| SCL | GPIO 22 |

```sh
blood run weather.main -- esp32 /dev/ttyUSB0
```

Every two seconds you get a line like `22.41 °C, 1003.12 hPa, 41.2 %`. Breath on the sensor and
the humidity goes up. If the board's SDO pin is tied high, its address is 0x77: add `0x77` at the
end of the command.

## The same on a Raspberry Pi 5

- Use 64-bit Raspberry Pi OS. Blood's default builds need the Pi 5's Armv8.2 CPU; on a Pi 4 the
  programs stop with "illegal instruction". The README's Raspberry Pi section has the commands to
  build them on a PC instead.
- Install Blood and Vein as in step 1, on the Pi.
- `sudo usermod -aG gpio,i2c "$USER"`, then log out and back in.
- For the BME280, turn on I2C: `sudo raspi-config` → *Interface Options* → *I2C*. Check with
  `sudo apt install i2c-tools && i2cdetect -y 1`: you should see `76` in the table.

| Part | Pi header pin |
| --- | --- |
| LED (through the resistor) | GPIO 18, pin 12; GND pin 14 |
| HC-SR501 | VCC pin 2 (5V), OUT GPIO 17 pin 11, GND pin 6 |
| BME280 | VIN pin 1 (3V3), SDA pin 3, SCL pin 5, GND pin 9 |

```sh
blood run blink.main
blood run lamp.main
blood run weather.main
```

## When it doesn't work

| What you see | What it means | Try |
| --- | --- | --- |
| `Disconnected` | The ESP32 does not answer Firmata | Check the port; flash the sketch again; pass the sketch's baud; close the Serial Monitor |
| `Io { code: 13 }` | Permission denied | Join the `dialout` (ESP32) or `gpio`/`i2c` (Pi) group, then log in again |
| `Io { code: 2 }` | No such device | Wrong port, or I2C not turned on (no `/dev/i2c-1`) |
| `NoChip` | No Raspberry Pi GPIO chip found | Run `gpiodetect`; set `VEIN_GPIOCHIP=/dev/gpiochipN` |
| `Busy { line: … }` | Another program holds that pin | Stop the other program or service |
| `NoAck { addr: … }` | Nothing answers at that I2C address | Check SDA/SCL and power; try `0x77` |
| `WrongChip { id: … }` | Another chip answers there | 0x60 is a BME280, 0x58 a BMP280; others are not supported |
| LED never lights | Wiring or pin | LED long leg towards the pin; try another resistor; run `blink` first |

## Tell us how it went

Open an issue at <https://github.com/PatrykDz95/vein/issues> with your board, OS, the command and
its output, whether it worked or not. Every first run on new hardware helps.
