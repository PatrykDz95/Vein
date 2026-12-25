// Devices for the emulated Pico (pico.mjs) that talk the way their datasheets say, timing included.
// Where a datasheet gives a range, the option for it can sit at either end; what the board does
// outside its own limits is kept in `faults`.

const us = (ns) => ns / 1000;

/** An MCP3008 (Microchip DS21295D): ten-bit results for eight channels. Modes 0 and 3. */
export function mcp3008(cs, values) {
  let clocks = 0; // rising edges since the start bit, which is the first
  let command = 0;
  let raised = -Infinity;
  const chip = {
    cs,
    miso: false,
    faults: [],
    reads: 0,
    select(ns) {
      if (ns - raised < 270) chip.faults.push(`chip select high for ${(ns - raised).toFixed(0)} ns, not 270`);
      clocks = command = 0;
      chip.lowered = ns;
      chip.first = true;
      chip.miso = true; // high impedance: here, a pull-up
    },
    deselect(ns) {
      raised = ns;
      if (clocks > 0) chip.reads++;
      if (clocks > 0 && clocks < 17) chip.faults.push(`deselected after ${clocks} clocks`);
    },
    edge(rising, mosi, selected, ns) {
      if (!selected) return;
      if (rising) {
        if (chip.first && ns - chip.lowered < 100) chip.faults.push(`clocked ${(ns - chip.lowered).toFixed(0)} ns after chip select`);
        chip.first = false;
        if (clocks === 0 && !mosi) return; // waiting for the start bit
        if (++clocks <= 5) command = (command << 1) | (mosi ? 1 : 0);
      } else if (clocks === 6) {
        chip.miso = false; // the null bit
      } else if (clocks > 6 && clocks <= 16) {
        const single = command & 8;
        chip.miso = single ? ((values[command & 7] >> (16 - clocks)) & 1) === 1 : false;
      }
    },
  };
  return chip;
}

/**
 * Chained MAX7219s (Maxim 19-4452): every rising clock shifts a bit in, selected or not, and the
 * rising chip select latches the last 16 bits of each chip.
 */
export function max7219(cs, chips) {
  let shift = [];
  const chain = {
    cs,
    miso: false,
    latches: 0,
    registers: Array.from({ length: chips }, () => new Array(16).fill(null)),
    select() {},
    deselect() {
      chain.latches++;
      for (let c = 0; c < chips; c++) {
        const bits = shift.slice(shift.length - 16 * (c + 1), shift.length - 16 * c);
        if (bits.length < 16) continue;
        const word = bits.reduce((v, b) => (v << 1) | b, 0);
        const register = (word >> 8) & 15;
        if (register) chain.registers[c][register] = word & 0xff;
      }
    },
    edge(rising, mosi) {
      if (!rising) return;
      shift.push(mosi ? 1 : 0);
      if (shift.length > 16 * chips) shift = shift.slice(-16 * chips);
    },
  };
  return chain;
}

/** An ADXL345's ID register (Analog Devices, rev. E): clock mode 3, a command byte, then data. */
export function adxl345(cs) {
  let clocks = 0;
  let command = 0;
  const chip = {
    cs,
    miso: false,
    commands: [],
    select() {
      clocks = command = 0;
      chip.miso = false;
    },
    deselect() {
      if (clocks) chip.commands.push(`${command.toString(16)}, ${clocks} clocks`);
    },
    edge(rising, mosi, selected) {
      if (!selected) return;
      if (rising) {
        if (++clocks <= 8) command = (command << 1) | (mosi ? 1 : 0);
      } else if (clocks >= 8) {
        chip.miso = command === 0x80 && ((0xe5 >> (7 - (clocks & 7))) & 1) === 1;
      }
    },
  };
  return chip;
}

/**
 * A DHT22 or DHT11 (Aosong AM2302 manual, table 3) with a pull-up: which one goes by how long the
 * board holds the line low. `answer` is how long it then takes to answer (10-200 us), `low`, `zero`
 * and `one` the parts of a bit (48-55, 22-30, 68-75 us).
 */
export function dht(board, pin, frames, timing) {
  let fell = null;
  let busy = false;
  const sensor = { ...timing, faults: [], starts: [] };
  board.onLine(pin, (driven, ns) => {
    if (busy) return;
    if (driven === false) {
      fell ??= ns;
      return;
    }
    if (fell === null) return;
    const held = us(ns - fell);
    fell = null;
    sensor.starts.push(held);
    if (held < 800) sensor.faults.push(`start of ${held.toFixed(0)} us`);
    const frame = held >= 18000 ? frames.dht11 : frames.dht22;
    const { answer, response, low, zero, one } = sensor;
    if (answer === null) return; // not there
    busy = true;
    let at = answer;
    const step = (level, after) => {
      board.after(at / 1000, () => board.drive(pin, level));
      at += after;
    };
    step(false, response);
    step(null, response);
    for (const byte of frame) {
      for (let b = 7; b >= 0; b--) {
        step(false, low);
        step(null, (byte >> b) & 1 ? one : zero);
      }
    }
    step(false, 50);
    step(null, 0);
    board.after((at + 1) / 1000, () => (busy = false));
  });
  return sensor;
}

const crc8 = (bytes) => {
  let crc = 0;
  for (let byte of bytes) {
    for (let i = 0; i < 8; i++, byte >>= 1) crc = (crc >> 1) ^ ((crc ^ byte) & 1 ? 0x8c : 0);
  }
  return crc;
};

/**
 * A DS18B20 (Maxim 19-7487) on a bus with a 4.7k pull-up. It answers a reset after `wait` us
 * (15-60) for `presence` us (60-240), samples a written bit `sample` us into its slot (15-60), and
 * holds a 0 for `hold` us from the start of a read slot (15 at least). `rise` is how long the line
 * takes to come up when it is let go. Powered from the line, it needs the board to drive it high
 * within 10 us of the convert command, for 750 ms.
 */
export function ds18b20(board, pin, celsius, timing) {
  const raw = Math.round(celsius * 16) & 0xffff;
  const pad = [raw & 0xff, raw >> 8, 0x4b, 0x46, 0x7f, 0xff, 0x0c, 0x10];
  pad.push(crc8(pad));
  const probe = { ...timing, faults: [], ones: [], zeros: [], reads: [], power: null };
  let state = 'idle';
  let fell = null; // when the board pulled the line low, if it does
  let last = null; // when the slot before began
  let released = 0;
  let powered = null; // when the board began to drive the line high
  let bits = [];
  let out = [];
  let sent = 0;
  const pull = (after, length) => {
    board.after(after / 1000, () => board.drive(pin, false));
    board.after((after + length) / 1000, () => board.drive(pin, null));
  };
  const within = (what, value, low, high) => {
    if (value < low || value > high) probe.faults.push(`${what}: ${value.toFixed(1)} us, not ${low}-${high}`);
  };
  const command = () => {
    const byte = bits.reduce((v, b, i) => v | (b << i), 0);
    bits = [];
    if (state === 'rom') {
      state = byte === 0xcc ? 'function' : 'idle';
    } else if (byte === 0x44) {
      state = 'converting';
      probe.power = { asked: released, from: Infinity, for: 0, blips: 0 };
    } else if (byte === 0xbe) {
      state = 'sending';
      out = pad.flatMap((b) => Array.from({ length: 8 }, (_, i) => (b >> i) & 1));
    } else {
      state = 'idle';
    }
  };
  const goesLow = (ns) => {
    fell = ns;
    if (state === 'converting' && probe.power.for === 0) probe.power.blips++;
    if (last !== null && state !== 'idle' && state !== 'converting') {
      within('a slot takes', us(ns - last), 61, Infinity);
      within('the line recovers for', us(ns - released), 1, Infinity);
    }
    last = ns;
    if (state === 'sending') {
      sent = out.shift() ?? 1;
      if (sent === 0) {
        board.drive(pin, false);
        board.after(probe.hold / 1000, () => {
          released = board.nanos;
          board.drive(pin, null);
        });
      }
    }
  };
  const letsGo = (ns) => {
    const low = us(ns - fell);
    fell = null;
    released = ns;
    if (low >= 480) {
      last = null;
      bits = [];
      state = probe.wait === null ? 'idle' : 'rom'; // null: not there
      if (state === 'rom') pull(probe.wait, probe.presence);
    } else if (state === 'sending') {
      probe.reads.push(low);
      within('a read slot starts low for', low, 1, 15);
      if (sent === 1 && probe.rise > 0) {
        board.drive(pin, false);
        board.after(probe.rise / 1000, () => board.drive(pin, null));
      }
    } else if (state === 'rom' || state === 'function') {
      if (low < 30) within('a 1 is low for', low, 1, 15);
      else within('a 0 is low for', low, 60, 120);
      (low < 30 ? probe.ones : probe.zeros).push(low);
      bits.push(low < probe.sample ? 1 : 0);
      if (bits.length === 8) command();
    }
  };
  board.onLine(pin, (driven, ns) => {
    if (powered !== null && driven !== true) {
      probe.power.for = (ns - powered) / 1e6;
      powered = null;
    }
    if (driven === false) {
      if (fell === null) goesLow(ns);
      return;
    }
    if (fell !== null) letsGo(ns);
    if (driven === true && state === 'converting' && powered === null) {
      powered = ns;
      probe.power.from = us(ns - probe.power.asked);
    }
  });
  return probe;
}

/** An HC-SR04: a trigger of 10 us or more, eight 40 kHz cycles, then the echo pulse. */
export function hcsr04(board, trigger, echo, millimetres) {
  const sensor = { millimetres, triggers: [], faults: [] };
  let rose = null;
  board.drive(echo, false);
  board.onLine(trigger, (driven, ns) => {
    if (driven === true) rose ??= ns;
    else if (rose !== null) {
      const width = us(ns - rose);
      rose = null;
      sensor.triggers.push(width);
      if (width < 10) sensor.faults.push(`a trigger of ${width.toFixed(1)} us`);
      const wide = sensor.millimetres === null ? 38 : (sensor.millimetres * 2) / 343;
      board.after(0.45, () => board.drive(echo, true));
      board.after(0.45 + wide, () => board.drive(echo, false));
    }
  });
  return sensor;
}

/** A 24LC512 EEPROM: two address bytes, then data; reads go on from the address. */
export function eeprom() {
  const chip = { memory: new Uint8Array(65536), written: 0 };
  let at = 0;
  let addressed = 0;
  chip.start = () => (addressed = 0);
  chip.write = (b) => {
    if (addressed < 2) {
      at = ((at << 8) | b) & 0xffff;
      addressed++;
    } else {
      chip.memory[at++ & 0xffff] = b;
      chip.written++;
    }
  };
  chip.read = () => chip.memory[at++ & 0xffff];
  return chip;
}
