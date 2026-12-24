# Changelog

## 0.1.0 (2026-12-24)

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
