// Runs the real vein-runner firmware for the Raspberry Pi Pico on an emulated one (rp2040js) and
// checks what it does: uploads over USB, saving to flash, pins, PIO, I2C, SPI, sensors with
// microsecond timing, memory, and how it takes programs that go wrong.
//
//   npm install
//   node pico.mjs vein-runner.ino.uf2 DIR
//
// DIR holds the example programs, and emudevices (devices/), as NAME.wasm, built with
// tools/build-mcu.sh NAME.vein_main.
// Prints a line for each check and exits with 1 if one fails. Needs no hardware; takes about two
// minutes.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { crc32 } from 'node:zlib';
import { flashFromUf2, PicoBoard } from './pico-board.mjs';
import { adxl345, dht, ds18b20, eeprom, hcsr04, max7219, mcp3008 } from './pico-devices.mjs';

const [uf2, programs, only] = process.argv.slice(2);
if (!uf2 || !programs) {
  console.error('usage: node pico.mjs FIRMWARE.uf2 DIR_OF_WASM [ONLY]');
  process.exit(2);
}
const firmware = flashFromUf2(readFileSync(uf2));
const program = (name) => readFileSync(join(programs, `${name}.wasm`));
const newPico = (options) => new PicoBoard(firmware.slice(), options);

let failures = 0;
let board = null;
function check(what, ok, detail = '') {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}${detail ? `: ${detail}` : ''}`);
  if (ok) return;
  failures++;
  if (board?.failure) console.log(`     the board: ${board.failure}`);
  if (board?.output) console.log(board.output.trimEnd().split('\n').slice(-8).map((l) => `     | ${l}`).join('\n'));
}
const near = (value, wanted, off) => Math.abs(value - wanted) <= off;

// ---- the upload protocol (src/vein_proto.h), as tools/upload speaks it ----

function upload(to, bytes) {
  const header = Buffer.alloc(13);
  header.write('VEIN');
  header[4] = 1;
  header.writeUInt32LE(bytes.length, 5);
  header.writeUInt32LE(crc32(bytes), 9);
  to.take();
  to.send(header);
  const ready = to.expect(/(READY|ERR[^\n]*)\r?\n/, 3000);
  if (!ready || ready[1] !== 'READY') return ready ? ready[1] : 'no answer';
  to.dropped = to.output.slice(0, ready.index);
  to.output = to.output.slice(ready.index + ready[0].length);
  for (let at = 0; at < bytes.length; at += 256) {
    to.send(bytes.subarray(at, at + 256));
    if (!to.run(3000, () => to.output.includes('.'))) return `stopped answering at byte ${at}`;
    to.output = to.output.slice(to.output.indexOf('.') + 1);
  }
  const done = to.expect(/(OK \d+|ERR[^\n]*)\r?\n/, 8000);
  if (!done) return 'no confirmation';
  to.output = to.output.slice(done.index + done[0].length);
  return done[1];
}

/** A new board that has been given `bytes` instead of its built-in program. */
function running(bytes, setUp = () => {}) {
  board = newPico();
  setUp(board);
  board.expect(/ready: ABI[^\n]*\n/, 5000);
  const answer = upload(board, bytes);
  if (answer !== `OK ${bytes.length}`) check('upload', false, answer);
  return board;
}

// ---- small WebAssembly modules, for programs that go wrong ----

const leb = (n) => {
  const out = [];
  do {
    out.push((n & 0x7f) | (n > 0x7f ? 0x80 : 0));
    n >>>= 7;
  } while (n);
  return out;
};
const sleb = (n) => {
  const out = [];
  for (;;) {
    const b = n & 0x7f;
    n >>= 7;
    if ((n === 0 && !(b & 0x40)) || (n === -1 && b & 0x40)) return [...out, b];
    out.push(b | 0x80);
  }
};
const vec = (items) => [...leb(items.length), ...items.flat()];
const str = (s) => [...leb(s.length), ...Buffer.from(s)];
const section = (id, body) => [id, ...leb(body.length), ...body];
const I32 = 0x7f;
const I64 = 0x7e;
const type = (params, results) => [0x60, ...vec(params.map((t) => [t])), ...vec(results.map((t) => [t]))];
const code = (locals, body) => {
  const all = [...vec(locals), ...body, 0x0b];
  return [...leb(all.length), ...all];
};
function module({ types, imports = [], functions, bodies, name = 'vein_main', data = [] }) {
  return Buffer.from([
    0, 0x61, 0x73, 0x6d, 1, 0, 0, 0,
    ...section(1, vec(types)),
    ...(imports.length ? section(2, vec(imports.map(([field, t]) => [...str('env'), ...str(field), 0, ...leb(t)]))) : []),
    ...section(3, vec(functions.map((t) => leb(t)))),
    ...section(5, vec([[0, 1]])),
    ...section(7, vec([[...str(name), 0, ...leb(imports.length)], [...str('memory'), 2, 0]])),
    ...section(10, vec(bodies)),
    ...(data.length ? section(11, vec(data)) : []),
  ]);
}
const returns = (value) => code([], [0x41, ...sleb(value)]);
const broken = {
  'without a vein_main': [
    module({ types: [type([], [I32])], functions: [0], bodies: [returns(0)], name: 'other' }),
    /vein_main: not exported; build with/,
  ],
  'with a data segment outside its memory': [
    module({ types: [type([], [I32])], functions: [0], bodies: [returns(0)], data: [[0, 0x41, ...sleb(70000), 0x0b, ...str('vein')]] }),
    /load: data segment out of bounds/,
  ],
  'with 600 locals': [
    module({ types: [type([], [I32])], functions: [0], bodies: [code([[...leb(600), I32]], [0x20, 0])] }),
    /vein_main: compiling function overran its stack height limit/,
  ],
  'that needs an import this runner lacks': [
    module({ types: [type([], [I32])], imports: [['vein_board_teleport', 0]], functions: [0], bodies: [returns(0)] }),
    /needs vein_board_teleport, which this vein-runner lacks/,
  ],
  'that recurses without end': [
    module({
      types: [type([], [I32]), type([I32], [I32])],
      functions: [0, 1],
      bodies: [code([], [0x41, 0, 0x10, 1]), code([], [0x20, 0, 0x41, 1, 0x6a, 0x10, 1, 0x41, 1, 0x6a])],
    }),
    /out of (C|wasm3) stack/,
  ],
  'that divides by zero': [
    module({ types: [type([], [I32])], functions: [0], bodies: [code([], [0x41, 1, 0x41, 0, 0x6d])] }),
    /divide by zero/,
  ],
};

// ---- devices ----

/** A BME280 with the BMP280 datasheet's example calibration: 25.08 C, 1006.53 hPa. */
function bme280() {
  const reg = new Uint8Array(256);
  const calibration = [27504, 26435, -1000, 36477, -10685, 3024, 2855, 140, -7, 15500, -14600, 6000];
  calibration.forEach((v, i) => {
    reg[0x88 + 2 * i] = v & 0xff;
    reg[0x89 + 2 * i] = (v >> 8) & 0xff;
  });
  reg[0xa1] = 75;
  reg[0xd0] = 0x60;
  reg.set([0x6a, 0x01, 0x00, 0x13, 0x29, 0x03, 30], 0xe1);
  reg.set([0x65, 0x5a, 0xc0, 0x7e, 0xed, 0x00, 0x75, 0x30], 0xf7);
  let at = 0;
  let addressed = false;
  return {
    start: () => (addressed = false),
    write: (b) => {
      if (addressed) reg[at++ & 0xff] = b;
      else at = b;
      addressed = true;
    },
    read: () => reg[at++ & 0xff],
  };
}

/** Collects what a WS2812 strip on `pin` would see: frames of bytes, and the bits' timing. */
function watchStrip(on, pin) {
  const strip = { frames: [], high0: [], high1: [], period: [] };
  let bits = [];
  let rose = 0;
  on.onPin((p, high, ns) => {
    if (p !== pin) return;
    if (high) {
      if (bits.length && ns - rose > 50000) {
        strip.frames.push(bits);
        bits = [];
      } else if (bits.length) {
        strip.period.push(ns - rose);
      }
      rose = ns;
    } else if (rose) {
      const width = ns - rose;
      const one = width > 600;
      (one ? strip.high1 : strip.high0).push(width);
      bits.push(one ? 1 : 0);
    }
  });
  strip.bytes = (i) => {
    const frame = strip.frames[i];
    let hex = '';
    for (let b = 0; b + 8 <= frame.length; b += 8) hex += parseInt(frame.slice(b, b + 8).join(''), 2).toString(16).padStart(2, '0');
    return hex;
  };
  return strip;
}

/** The width of the last whole pulse on `pin`, in microseconds, and the time between two. */
function watchPulses(on, pin) {
  const seen = { width: 0, period: 0 };
  let rose = 0;
  on.onPin((p, high, ns) => {
    if (p !== pin) return;
    if (high) {
      if (rose) seen.period = (ns - rose) / 1000;
      rose = ns;
    } else if (rose) seen.width = (ns - rose) / 1000;
  });
  return seen;
}

// ---- the checks ----

const memory = [];
function report(name) {
  const text = board.output;
  const figure = (pattern) => pattern.exec(text)?.[1];
  memory.push(
    `${name.padEnd(12)} free ${figure(/starting the program: (\d+) KB/) ?? '?'} KB, lowest ${figure(/lowest free memory while it ran: (\d+) KB/) ?? '?'} KB, C stack ${figure(/C stack: (\d+ KB used of \d+ KB)/) ?? '?'}`,
  );
}

/** Stops the running program with an upload of the blink, and notes its figures. */
function replaceWithBlink(name) {
  const before = board.output;
  const blink = program('mcublink');
  const header = upload(board, blink);
  // upload() drops what came before its answer; the figures come between the two
  board.output = before + board.dropped + board.output;
  report(name);
  return header === `OK ${blink.length}`;
}

const checks = {
  boot() {
    board = newPico();
    const led = [];
    board.onPin((pin, high, ns) => pin === 25 && led.push([high, ns / 1e6]));
    const start = board.expect(/vein-runner ([\d.]+) ready: ABI (\d+), programs up to (\d+) KB, free heap (\d+)/, 5000);
    check('boots and says so over USB', start !== null, start?.[0]);
    check('runs the built-in blink', board.expect(/Hello from Blood!/, 4000) !== null);
    board.run(3000);
    const rises = led.filter(([high]) => high).length;
    check('the LED on GPIO 25 blinks', rises >= 4, `${rises} times in 3 s`);
  },

  withoutUsb() {
    board = newPico({ usb: false });
    let changes = 0;
    board.onPin((pin) => pin === 25 && changes++);
    board.run(5000);
    check('runs from a power supply, with no computer attached', changes >= 6, `${changes} LED changes in 5 s`);
  },

  uploads() {
    board = newPico();
    board.expect(/ready: ABI[^\n]*\n/, 5000);
    const free = [];
    let failed = null;
    for (let i = 0; i < 8 && !failed; i++) {
      const name = i % 2 ? 'mculamp' : 'mcublink';
      const answer = upload(board, program(name));
      if (answer !== `OK ${program(name).length}`) failed = `upload ${i + 1} (${name}): ${answer}`;
      const start = board.expect(/starting the program: (\d+) KB free/, 3000);
      if (!start) failed ??= `${name} did not start`;
      else if (name === 'mcublink') free.push(Number(start[1]));
      board.run(300);
    }
    check('replaces a running program eight times', failed === null, failed ?? '');
    check('without losing memory', free.at(-1) >= free[0], `${free.join(', ')} KB free as the blink starts`);

    const bad = Buffer.from(program('mcublink'));
    const crcWrong = (() => {
      const header = Buffer.alloc(13);
      header.write('VEIN');
      header[4] = 1;
      header.writeUInt32LE(300, 5);
      header.writeUInt32LE((crc32(bad.subarray(0, 300)) ^ 1) >>> 0, 9);
      board.take();
      board.send(header);
      if (!board.expect(/READY/, 3000)) return 'no READY';
      board.send(bad.subarray(0, 256));
      board.run(1000, () => /READY\r?\n\./.test(board.output));
      board.send(bad.subarray(256, 300));
      return board.expect(/(OK|ERR)[^\n]*/, 3000)?.[0] ?? 'nothing';
    })();
    check('refuses an upload with a wrong checksum', crcWrong.startsWith('ERR crc'), crcWrong);
  },

  saving() {
    running(program('mcutoggle'));
    board.expect(/toggle: /, 3000);
    // "VEIW", then the network's name and the password, each after its length: kept in the last
    // sector, next to the program. (A plain Pico has no Wi-Fi to try them on.)
    board.send(Buffer.from('VEIW\x08MyWifi-1\x0bsecret 1234', 'latin1'));
    const kept = board.expect(/OK wifi/, 3000) !== null && board.run(500);
    const sector = Buffer.from(board.flash).lastIndexOf('VEIF');
    const settings = Buffer.from(board.flash).toString('latin1', sector + 16, sector + 37);
    check('keeps Wi-Fi settings', kept && sector > 0 && settings === 'MyWifi-1\0secret 1234\0');
    board = board.reset();
    const back = board.expect(/loaded the saved program/, 5000) && board.expect(/toggle: /, 3000);
    check('a saved program comes back after a power cycle', back !== null);
    const levels = [];
    board.onPin((pin, high) => pin === 25 && levels.push(high));
    for (const [ms, level] of [[100, false], [200, true]]) board.after(ms, () => board.drive(4, level));
    board.run(1200);
    check('its button switches the LED', levels.at(-1) === true && /toggle: on/i.test(board.output));
    check('and it is replaced cleanly', replaceWithBlink('mcutoggle'));
  },

  bench() {
    running(program('mcubench'));
    const done = board.expect(/bench: summary ([^\r\n]*)/, 20000);
    check('the benchmark finishes', done !== null, done?.[1]);
    board.expect(/C stack: [^\n]*\n/, 3000);
    report('mcubench');
  },

  sensor() {
    // At 0x77: finding it means that nobody answering at 0x76 was told apart from an error.
    // With the SSD1306 display it is for, too: the example that needs the most memory.
    const display = { start: () => {}, write: () => display.bytes++, read: () => 0, bytes: 0 };
    running(program('mcuweather'), (b) => b.attachI2c(0, new Map([[0x77, bme280()], [0x3c, display]])));
    const line = board.expect(/([\d.]+) .+C, ([\d.]+) hPa, ([\d.]+) %/, 5000);
    check('reads a BME280 at 0x77 over I2C', line !== null && line[1] === '25.08' && line[2] === '1006.53' && line[3] === '54.9', line?.slice(1).join(' '));
    board.run(3000);
    check('draws on an SSD1306 display', display.bytes > 1024, `${display.bytes} bytes`);
    check('the weather program is replaced cleanly', replaceWithBlink('mcuweather'));
    const left = Number(/lowest free memory while it ran: (\d+) KB/.exec(board.output)?.[1]);
    check('it leaves 20 KB of memory or more', left >= 20, `${left} KB`);

    running(program('mcuweather'));
    check('says that no BME280 is there', board.expect(/no BME280 at 0x76 or 0x77/, 5000) !== null);
    const lowest = board.expect(/starting the program: (\d+) KB[^]*lowest free memory while it ran: (\d+) KB/, 3000);
    check('and how little memory was left', lowest !== null && Number(lowest[2]) < Number(lowest[1]) - 100, `${lowest?.[2]} of ${lowest?.[1]} KB`);
  },

  strip() {
    // The HC-SR04's echo: 1166 us is 20 cm.
    let trigger = false;
    let strip = null;
    running(program('mcuparking'), (b) => {
      b.drive(5, false);
      strip = watchStrip(b, 13);
      b.onPin((pin, high) => {
        if (pin !== 4) return;
        if (trigger && !high) {
          b.after(0.1, () => b.drive(5, true));
          b.after(0.1 + 1.166, () => b.drive(5, false));
        }
        trigger = high;
      });
    });
    const distance = board.expect(/parking: (\d+) cm/, 3000);
    check('measures 20 cm with an HC-SR04', distance !== null && near(Number(distance[1]), 20, 1), distance?.[0]);
    board.run(700, () => strip.frames.length >= 3);
    const wanted = '320000'.repeat(3) + '253e00'.repeat(3) + '004500' + '000000';
    check('sends the WS2812 strip its colours', strip.frames.length > 0 && strip.bytes(0) === wanted, strip.frames.length ? strip.bytes(0) : 'nothing');
    const range = (list) => `${Math.min(...list).toFixed(0)}-${Math.max(...list).toFixed(0)}`;
    const timing = strip.high0.every((t) => near(t, 400, 150)) && strip.high1.every((t) => near(t, 800, 150)) && strip.period.every((t) => near(t, 1250, 150));
    check('with WS2812 timing', timing, `0 high ${range(strip.high0)} ns, 1 high ${range(strip.high1)} ns, bit ${range(strip.period)} ns`);
    check('the parking program is replaced cleanly', replaceWithBlink('mcuparking'));
  },

  knob() {
    const [A, B, SWITCH, SERVO] = [18, 19, 21, 13];
    running(program('mcuknob'));
    const servo = watchPulses(board, SERVO);
    board.expect(/knob: /, 3000);
    board.run(100);
    check('a servo at 90 degrees gets 1500 us every 20 ms', near(servo.width, 1500, 3) && near(servo.period, 20000, 5), `${servo.width.toFixed(1)} us every ${(servo.period / 1000).toFixed(3)} ms`);
    // One click clockwise: A changes first, four changes in all.
    const turn = (clicks, usBetween, first = A, second = B) => {
      const steps = [[first, false], [second, false], [first, true], [second, true]];
      for (let i = 0; i < clicks * 4; i++) board.after((i * usBetween) / 1000, () => board.drive(...steps[i % 4]));
      board.run((clicks * 4 * usBetween) / 1000 + 80);
    };
    turn(1, 2000);
    check('a click of the knob turns it 5 degrees', near(servo.width, 1555.6, 3), `${servo.width.toFixed(1)} us`);
    turn(9, 40);
    check('nine clicks in 1.4 ms are all counted', near(servo.width, 2055.6, 3), `${servo.width.toFixed(1)} us`);
    turn(4, 1000, B, A);
    check('and four the other way', near(servo.width, 1833.3, 3), `${servo.width.toFixed(1)} us`);
    board.drive(SWITCH, false);
    board.run(80);
    board.drive(SWITCH, true);
    board.run(1300);
    check('a click on the knob brings it back to the middle', near(servo.width, 1500, 3), `${servo.width.toFixed(1)} us`);
    check('the knob program is replaced cleanly', replaceWithBlink('mcuknob'));
    // Its encoder must have given the state machine back.
    const answer = upload(board, program('mcuknob'));
    board.expect(/knob: /, 3000);
    board.run(100);
    turn(1, 2000);
    check('and works a second time', answer.startsWith('OK') && near(servo.width, 1555.6, 3), `${servo.width.toFixed(1)} us`);
  },

  devices() {
    // firmware/emu-test/devices logs what it reads, round after round. The devices keep to their
    // datasheets, at one end of every range in the first round and at the other in the second.
    const values = [0, 1, 512, 682, 341, 1022, 1023, 300];
    let adc, matrix, accelerometer, memory, humidity, probe, sonar;
    running(program('emudevices'), (b) => {
      adc = mcp3008(17, values);
      matrix = max7219(20, 2);
      accelerometer = adxl345(21);
      b.attachSpi(0, [adc, matrix, accelerometer]);
      memory = eeprom();
      b.attachI2c(0, new Map([[0x50, memory]]));
      const frames = { dht22: [0x02, 0x29, 0x80, 0x65, 0x10], dht11: [45, 0, 23, 1, 69] };
      humidity = dht(b, 14, frames, { answer: 10, response: 75, low: 48, zero: 22, one: 68 });
      probe = ds18b20(b, 15, -10.125, { wait: 15, presence: 60, sample: 15, hold: 15, rise: 0 });
      sonar = hcsr04(b, 2, 3, 20);
    });
    // What a round logged about one thing. Rounds take 2 s; a stuck board says nothing.
    const round = (n) => {
      board.run(6000, () => board.output.includes(`round ${n} done`));
      const lines = board.output.split(/\r?\n/);
      const from = lines.indexOf(`round ${n}`);
      const own = from < 0 ? [] : lines.slice(from + 1, lines.indexOf(`round ${n} done`));
      return (what) => own.filter((l) => l.startsWith(`${what}: `)).map((l) => l.slice(what.length + 2)).join('; ') || 'nothing';
    };
    const range = (list) => (list.length ? `${Math.min(...list).toFixed(1)}-${Math.max(...list).toFixed(1)}` : 'none');

    const first = round(1);
    check('SPI in mode 3 works from the first transfer', accelerometer.commands[0] === '80, 16 clocks' && /mode 3: id 229\r?\nround 1\r?\n/.test(board.output), accelerometer.commands[0]);
    const read = first('adc');
    check('reads the eight channels of an MCP3008', read === values.join(' ') && adc.reads >= 8 && adc.faults.length === 0, adc.faults[0] ?? read);
    const wanted = [[0x80, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 1]].map((digits) => [...digits, 0, 7, 7, 1].join());
    const shown = matrix.registers.map((r) => r.slice(1, 13).join());
    check('sets up and draws on two chained MAX7219s, on the same bus', shown.join() === wanted.join() && matrix.latches % 21 === 0, `${matrix.latches} latches`);
    const speeds = [adc, accelerometer, matrix].map((d) => d.fastest / 1e6);
    check('at the speeds asked for, or just under', speeds.every((mhz, i) => mhz <= [1.35, 5, 10][i] && mhz >= [1.35, 5, 10][i] * 0.75), `${speeds.map((mhz) => mhz.toFixed(2)).join(', ')} MHz for 1.35, 5 and 10`);

    const quick = `${first('dht22')}, ${first('dht11')}, ${first('ds18b20')}, ${first('distance')}`;
    check('reads a DHT22, a DHT11, a DS18B20 and an HC-SR04 at their quickest', /^-101 553, 231 450, -1012, (19|20) mm$/.test(quick), quick);

    const sum = (n) => Array.from({ length: n - 2 }, (_, i) => (i + 2) & 0xff).reduce((x, y) => x + y, 0);
    const long = [first('i2c write 200'), first('i2c read 200'), first('i2c write 256'), first('i2c read 256')].join(', ');
    check('writes and reads 200 and 256 bytes over I2C', long === `ok, sum ${sum(200)}, ok, sum ${sum(256)}`, long);
    const tooLong = `${first('i2c write 300')}, ${first('i2c read 300')}`;
    check('refuses 300 instead of cutting them short', tooLong === 'Error.Io { code: 90 }, Error.Io { code: 90 }' && memory.written === 198 + 254, tooLong);
    const hz = board.i2cClock(0);
    const lastRead = board.i2cLog.slice(-3).join(' ');
    check('at 100 kHz, reading after a repeated start', near(hz, 100000, 1000) && lastRead === 'S 50w Sr 50r P', `${(hz / 1000).toFixed(1)} kHz, ${lastRead}`);
    const slow = [first('spi at 0 Hz'), first('spi at 500 Hz'), first('spi at 1000 Hz')].join(', ');
    check('refuses SPI speeds the chip cannot make', slow === 'Error.Io { code: 22 }, Error.Io { code: 22 }, 1', slow);

    Object.assign(humidity, { answer: 200, response: 85, low: 55, zero: 30, one: 75 });
    Object.assign(probe, { wait: 60, presence: 240, sample: 60, hold: 60, rise: 5 });
    sonar.millimetres = 4000;
    const second = round(2);
    const lazy = `${second('dht22')}, ${second('dht11')}, ${second('ds18b20')}, ${second('distance')}`;
    check('and at their slowest', /^-101 553, 231 450, -1012, (3999|4000|4001) mm$/.test(lazy), lazy);

    Object.assign(humidity, { answer: null });
    Object.assign(probe, { wait: null });
    sonar.millimetres = null;
    const third = round(3);
    const missing = `${third('dht22')}, ${third('ds18b20')}, ${third('distance')}`;
    check('and says when they do not answer', missing === 'Error.NoAck { addr: 0 }, Error.NoAck { addr: 0 }, none', missing);

    const faults = [...humidity.faults, ...probe.faults, ...sonar.faults];
    check('keeps to their timing', faults.length === 0 && probe.reads.length === 144, faults[0] ?? `1-Wire 1 low ${range(probe.ones)} us, 0 low ${range(probe.zeros)} us, read ${range(probe.reads)} us; triggers ${range(sonar.triggers)} us`);
    const power = probe.power;
    check('powers a DS18B20 from its data line while it measures', power !== null && power.from <= 10 && power.for >= 750 && power.blips === 0, power ? `after ${power.from.toFixed(1)} us, for ${power.for.toFixed(1)} ms, ${power.blips} blips` : 'never');
    check('the devices program is replaced cleanly', replaceWithBlink('emudevices'));
  },

  larger() {
    for (const name of ['mcuclock', 'mcunet', 'mcucloud']) {
      running(program(name));
      board.run(2500);
      const text = board.output;
      const compiled = text.includes('starting the program') && !/vein: (load|link|parse|vein_main:|out of|needs)/.test(text);
      check(`${name} loads and runs`, compiled && board.failure === null);
      if (!replaceWithBlink(name)) check(`${name} is replaced cleanly`, false);
    }
  },

  goneWrong() {
    for (const [what, [bytes, expected]] of Object.entries(broken)) {
      running(bytes);
      const said = board.expect(expected, 8000);
      const alive = said !== null && upload(board, program('mcublink')).startsWith('OK') && board.expect(/Hello from Blood/, 3000) !== null;
      check(`a program ${what} is reported, and the board goes on`, alive, said?.[0]);
    }
  },

  sleep() {
    const sleeper = module({
      types: [type([], [I32]), type([I64], [I32])],
      imports: [['vein_board_wake_reason', 0], ['vein_board_deep_sleep', 1]],
      functions: [0],
      bodies: [code([], [0x10, 0, 0x04, I32, 0x41, ...sleb(77), 0x05, 0x42, ...sleb(2000000), 0x10, 1, 0x0b])],
    });
    running(sleeper);
    const before = board.millis;
    board.run(6000, () => board.rebooted);
    check('deep sleep restarts the board when the time is up', board.rebooted && near(board.millis - before, 2000, 400), `after ${(board.millis - before).toFixed(0)} ms`);
    board = board.rebootedBoard();
    check('and the program knows it woke up', board.expect(/vein_main returned 77/, 5000) !== null);
  },
};

const started = Date.now();
for (const [name, run] of Object.entries(checks)) {
  if (only && !only.split(',').includes(name)) continue;
  try {
    run();
  } catch (error) {
    check(name, false, error.stack);
  }
}
if (memory.length) console.log(`\nMemory on the emulated Pico:\n  ${memory.join('\n  ')}`);
console.log(`\n${failures ? `${failures} checks failed` : 'all checks passed'} in ${Math.round((Date.now() - started) / 1000)} s`);
process.exit(failures ? 1 : 0);
