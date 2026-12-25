// A Raspberry Pi Pico that runs real firmware: rp2040js's processor and peripherals, with what
// vein-runner needs added on top:
//   - flash that can be erased and programmed (rp2040js only reads it): the boot ROM's two flash
//     routines are caught when the processor reaches them, and the flash survives a reset
//   - the processor and the PIO state machines on one clock, dividers and delays included, so PIO
//     waveforms have real timing (rp2040js runs PIO on its own, as fast as it can)
//   - pins that read what they would on the board: what drives them, or else their pull
//   - time that only moves with the emulated clock, so runs are repeatable
import { ConsoleLogger, LogLevel, RP2040, USBCDC } from 'rp2040js';
import { bootrom } from './bootrom.mjs';

const FLASH = 0x10000000;
const FLASH_SIZE = 2 * 1024 * 1024;
const RAM = 0x20000000;
const bootromB1 = bootrom();

/** The contents of a .uf2 file as a 2 MB flash image. */
export function flashFromUf2(file) {
  const flash = new Uint8Array(FLASH_SIZE).fill(0xff);
  for (let at = 0; at + 512 <= file.length; at += 512) {
    const block = new DataView(file.buffer, file.byteOffset + at, 512);
    if (block.getUint32(0, true) !== 0x0a324655) throw new Error('not a UF2 file');
    const address = block.getUint32(12, true) - FLASH;
    flash.set(file.subarray(at + 32, at + 32 + block.getUint32(16, true)), address);
  }
  return flash;
}

// Where the boot ROM's function table says a routine is, by its two-letter code.
function romFunction(code) {
  const rom = new DataView(bootromB1.buffer);
  const wanted = code.charCodeAt(0) | (code.charCodeAt(1) << 8);
  for (let at = rom.getUint16(0x14, true); rom.getUint16(at, true) !== 0; at += 4) {
    if (rom.getUint16(at, true) === wanted) return rom.getUint16(at + 2, true) & ~1;
  }
  throw new Error(`no ${code} in the boot ROM`);
}

export class PicoBoard {
  /**
   * Powers the board up with `flash` (which it writes to, as the firmware does). Without `usb`
   * it runs from a power supply, with no computer at the other end.
   */
  constructor(flash, { scratch, usb = true } = {}) {
    this.flash = flash;
    this.output = '';
    this.failure = null;
    this.connected = false;
    this.rebooted = false;
    this.flashWrites = 0;
    const mcu = new RP2040();
    this.mcu = mcu;
    mcu.logger = new ConsoleLogger(LogLevel.Error, false);
    mcu.loadBootrom(bootromB1);
    mcu.flash.set(flash);
    mcu.onBreak = (code) => {
      this.failure = `BKPT ${code} at ${(mcu.core.PC >>> 0).toString(16)}`;
    };
    const watchdog = mcu.peripherals[0x40058];
    if (scratch) watchdog.scratchData.set(scratch);
    watchdog.onWatchdogTrigger = () => {
      watchdog.timer.enable = false; // or it goes off again at once, for ever
      this.rebooted = true;
    };
    this.watchdog = watchdog;

    const ignore = () => {};
    this.rom = new Map([
      [romFunction('IF'), ignore], // connect_internal_flash
      [romFunction('EX'), ignore], // flash_exit_xip
      [romFunction('FC'), ignore], // flash_flush_cache
      [romFunction('CX'), ignore], // flash_enter_cmd_xip
      [romFunction('RE'), (r) => this.erase(r[0], r[1])],
      [romFunction('RP'), (r) => this.program(r[0], r[1], r[2])],
    ]);

    // On the chip an unacknowledged byte empties the TX FIFO, which raises TX_EMPTY; the SDK waits
    // for that before it looks at why. rp2040js leaves the interrupt out.
    for (const i2c of mcu.i2c) {
      const abort = i2c.abort.bind(i2c);
      i2c.abort = (reason) => {
        abort(reason);
        i2c.setInterrupts(1 << 4);
      };
    }

    // The runtime clears the inter-core FIFO's error flags; rp2040js, with one core, warns of it.
    const sioWrite = mcu.sio.writeUint32.bind(mcu.sio);
    mcu.sio.writeUint32 = (offset, value) => {
      if (offset !== 0x50) sioWrite(offset, value);
    };

    this.cycles = 0;
    this.pioBusy = false;
    this.pio = mcu.pio.map((pio) => {
      pio.run = () => {}; // advance() steps it instead
      for (const m of pio.machines) {
        // A word written to a stalled state machine starts it at once: be up to date first.
        const write = m.writeFIFO.bind(m);
        m.writeFIFO = (value) => {
          this.advance();
          write(value);
        };
      }
      return pio;
    });
    this.pinListeners = [];
    this.lineListeners = {};
    this.pinTime = null;
    this.external = new Array(mcu.gpio.length).fill(null);
    mcu.gpio.forEach((pin, i) => {
      // A pin reads what drives it from outside, else its own output, else its pull.
      Object.defineProperty(pin, 'rawInputValue', {
        get: () => {
          if (this.external[i] !== null) return this.external[i];
          if (pin.outputEnable) return pin.outputValue;
          return pin.pullupEnabled && !pin.pulldownEnabled;
        },
        set: () => {},
        configurable: true,
      });
      pin.addListener((state) => {
        const ns = this.pinTime ?? this.nanos;
        const driven = state > 1 ? null : state === 1;
        for (const listen of this.lineListeners[i] ?? []) listen(driven, ns);
        if (state > 1) return;
        for (const listen of this.pinListeners) listen(i, state === 1, ns);
      });
    });

    if (usb) this.plugIn();
    mcu.core.PC = FLASH;
  }

  plugIn() {
    this.cdc = new USBCDC(this.mcu.usbCtrl);
    this.cdc.onDeviceConnected = () => {
      this.connected = true;
    };
    this.cdc.onSerialData = (bytes) => {
      for (const b of bytes) this.output += String.fromCharCode(b);
    };
  }

  /**
   * Puts I2C devices on a bus (0 or 1): a map from address to { start(), write(byte), read() }.
   * Addresses not in it do not acknowledge.
   */
  attachI2c(bus, devices) {
    const i2c = this.mcu.i2c[bus];
    let device = null;
    // What goes over the wires, for devices that care: "S 50w", "Sr 50r", "P".
    this.i2cLog = [];
    i2c.onStart = (again) => {
      this.i2cLog.push(again ? 'Sr' : 'S');
      i2c.completeStart();
    };
    i2c.onStop = () => {
      this.i2cLog.push('P');
      i2c.completeStop();
    };
    i2c.onConnect = (address, mode) => {
      device = devices.get(address) ?? null;
      this.i2cLog[this.i2cLog.length - 1] += ` ${address.toString(16)}${mode === 0 ? 'w' : 'r'}`;
      if (device && mode === 0) device.start();
      i2c.completeConnect(device !== null);
    };
    i2c.onWriteByte = (byte) => {
      device.write(byte);
      i2c.completeWrite(true);
    };
    i2c.onReadByte = () => i2c.completeRead(device.read());
  }

  /** The clock a bus (0 or 1) runs at, in Hz, from its high and low counts. */
  i2cClock(bus) {
    const i2c = this.mcu.i2c[bus];
    return this.mcu.clkSys / (i2c.sclHighPeriod + i2c.sclLowPeriod);
  }

  /**
   * Puts devices on an SPI bus (0 or 1): { cs, select(ns), deselect(ns), edge(rising, mosi, selected, ns), miso }.
   * rp2040js hands over whole words; here they go bit by bit, with the clock edges a device sees
   * in the mode and at the speed the firmware set, and with the edge there is when the clock's
   * idle level changes. A device is selected while its chip select is driven low; `fastest` is the
   * highest clock it saw, in Hz.
   */
  attachSpi(bus, devices) {
    const spi = this.mcu.spi[bus];
    let clock = false;
    let mosi = false;
    const edge = (level, ns) => {
      if (level === clock) return;
      clock = level;
      for (const d of devices) d.edge(level, mosi, d.selected, ns);
    };
    for (const d of devices) {
      d.selected = false;
      this.onLine(d.cs, (driven, ns) => {
        const selected = driven === false;
        if (selected === d.selected) return;
        d.selected = selected;
        if (selected) d.select(ns);
        else d.deselect(ns);
      });
    }
    const write = spi.writeUint32.bind(spi);
    spi.writeUint32 = (offset, value) => {
      write(offset, value);
      if (offset === 0) edge((spi.control0 & 0x40) !== 0, this.nanos); // SPO: how the clock idles
    };
    spi.onTransmit = (word) => {
      const { clockFrequency: hz, dataBits: bits } = spi;
      if (!hz) return; // no clock: the word never leaves, as on the chip
      const idle = (spi.control0 & 0x40) !== 0;
      const secondEdge = (spi.control0 & 0x80) !== 0; // SPH: data is sampled on the second edge
      const half = 5e8 / hz;
      const start = this.nanos;
      let got = 0;
      const sample = () => {
        const out = devices.find((d) => d.selected);
        got = (got << 1) | (out?.miso ? 1 : 0);
      };
      for (let i = 0; i < bits; i++) {
        const bit = ((word >> (bits - 1 - i)) & 1) === 1;
        const at = start + 2 * i * half;
        if (!secondEdge) {
          mosi = bit;
          sample();
          edge(!idle, at + half);
          edge(idle, at + 2 * half);
        } else {
          edge(!idle, at + half);
          mosi = bit;
          sample();
          edge(idle, at + 2 * half);
        }
      }
      for (const d of devices) if (d.selected) d.fastest = Math.max(d.fastest ?? 0, hz);
      this.after((2 * bits * half) / 1e6, () => spi.completeTransmit(got));
    };
  }

  /** A power cycle: the same flash, everything else from scratch. */
  reset() {
    return new PicoBoard(this.flash);
  }

  /** What the watchdog does: like reset(), with the scratch registers kept. */
  rebootedBoard() {
    return new PicoBoard(this.flash, { scratch: this.watchdog.scratchData });
  }

  get nanos() {
    return this.mcu.clock.nanos;
  }

  get millis() {
    return this.nanos / 1e6;
  }

  erase(offset, count) {
    this.mcu.flash.fill(0xff, offset, offset + count);
    this.flash.fill(0xff, offset, offset + count);
    this.flashWrites++;
  }

  program(offset, from, count) {
    // Programming can only clear bits, as on the chip.
    for (let i = 0; i < count; i++) {
      const byte = this.mcu.readUint8(from + i) & this.mcu.flash[offset + i];
      this.mcu.flash[offset + i] = byte;
      this.flash[offset + i] = byte;
    }
    this.flashWrites++;
  }

  /** Drives a pin from outside; null lets go of it. */
  drive(pin, level) {
    this.advance(true);
    this.external[pin] = level;
    this.mcu.gpio[pin].setInputValue(this.mcu.gpio[pin].rawInputValue);
    this.advance(true);
  }

  /** Calls `fn` when the emulated clock reaches `ms` milliseconds from now. */
  after(ms, fn) {
    const alarm = this.mcu.clock.createAlarm(fn);
    alarm.schedule(ms * 1e6);
  }

  onPin(listener) {
    this.pinListeners.push(listener);
    return () => {
      this.pinListeners = this.pinListeners.filter((l) => l !== listener);
    };
  }

  /** Calls `listener` with what the firmware does to one pin: true, false, or null for letting go. */
  onLine(pin, listener) {
    (this.lineListeners[pin] ??= []).push(listener);
  }

  // Brings the PIO state machines up to the processor's time. A state machine's `cycles` count its
  // instructions with their delays; it runs one PIO cycle per `divider` system cycles. The
  // encoder program polls its pins at full speed for as long as it is loaded: between two pin
  // changes only a few of its rounds are run, and `thorough` runs them around each change.
  advance(thorough = false) {
    const nsPerCycle = 1e9 / this.mcu.clkSys;
    this.pioBusy = false;
    for (const pio of this.pio) {
      if (pio.stopped) continue;
      for (const m of pio.machines) {
        if (!m.enabled) {
          m.veinBase = undefined;
          continue;
        }
        const divider = (m.clockDivInt || 65536) + m.clockDivFrac / 256;
        if (m.veinBase === undefined || m.veinDivider !== divider) {
          m.veinBase = this.cycles - m.cycles * divider;
          m.veinDivider = divider;
        }
        const target = Math.floor((this.cycles - m.veinBase) / divider);
        if (divider === 1) {
            if (thorough || target - m.cycles >= 2000) {
            if (target - m.cycles > 60) m.cycles = target - 60;
            for (let i = 0; i < 60; i++) m.step();
            m.cycles = Math.max(m.cycles, target);
          }
          continue;
        }
        while (m.cycles < target) {
          this.pinTime = this.nanos - (this.cycles - (m.veinBase + m.cycles * divider)) * nsPerCycle;
          m.step();
          pio.checkChangedPins();
          if (m.waiting) {
            if (m.cycles < target) m.cycles = target;
            break;
          }
        }
        if (!m.waiting) this.pioBusy = true;
      }
    }
    this.pinTime = null;
  }

  /** Runs for `ms` emulated milliseconds, or until `done()` is true (checked every 0.1 ms). */
  run(ms, done = null) {
    const { mcu } = this;
    const { core, clock } = mcu;
    const end = this.nanos + ms * 1e6;
    let nextCheck = this.nanos;
    let sinceAdvance = 0;
    while (clock.nanos < end) {
      if (clock.nanos >= nextCheck) {
        if (done && done()) return true;
        if (this.failure || this.rebooted) return done ? !!done() : false;
        nextCheck = clock.nanos + 1e5;
      }
      const cycleNanos = 1e9 / mcu.clkSys;
      if (core.waiting) {
        let ns = clock.nextAlarm ? Math.max(clock.nanosToNextAlarm, cycleNanos) : 1e4;
        ns = Math.min(ns, this.pioBusy ? 1000 : 1e5);
        this.cycles += ns / cycleNanos;
        clock.tick(ns);
        this.advance();
        continue;
      }
      if (core.PC < 0x4000) {
        const hook = this.rom.get(core.PC & ~1);
        if (hook) {
          hook(core.registers);
          core.PC = core.LR & ~1;
          continue;
        }
      }
      const spent = core.executeInstruction();
      this.cycles += spent;
      clock.tick(spent * cycleNanos);
      sinceAdvance += spent;
      if (sinceAdvance >= 128) {
        sinceAdvance = 0;
        this.advance();
        if (core.IPSR === 3 && !this.failure) this.failure = this.fault();
      }
    }
    return done ? !!done() : true;
  }

  fault() {
    const { core } = this.mcu;
    const sp = core.SP >>> 0;
    const word = (i) => (this.mcu.readUint32(sp + 4 * i) >>> 0).toString(16);
    return `hard fault: stacked PC ${word(6)}, LR ${word(5)}, SP ${sp.toString(16)}`;
  }

  /** Runs until the board prints something that matches; returns the match, or null. */
  expect(pattern, ms) {
    let match = null;
    this.run(ms, () => (match = pattern.exec(this.output)) !== null);
    return match;
  }

  /** Takes what the board has printed so far. */
  take() {
    const text = this.output;
    this.output = '';
    return text;
  }

  send(bytes) {
    for (const b of bytes) {
      // The host keeps up to 512 bytes in flight: wait for the board to take them.
      if (this.cdc.txFIFO.full) this.run(2000, () => !this.cdc.txFIFO.full);
      this.cdc.sendSerialByte(b);
    }
  }

  ram(address, length) {
    return this.mcu.sram.subarray(address - RAM, address - RAM + length);
  }
}
