// The RP2040's boot ROM, revision B1, which the firmware calls for flash writes, memcpy and
// floating point, as on a real Pico. Fetched rather than kept here: most of it is BSD-3-Clause
// (raspberrypi/pico-bootrom-rp2040), but its floating-point part may only be used on a Raspberry
// Pi device, or under the GPL v2. rp2040js's demos carry it as a list of numbers.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';

const URL_B1 = 'https://raw.githubusercontent.com/wokwi/rp2040js/f51207d8992266da29100434d5bd8d0aee61146d/demo/bootrom.ts';
const SHA256 = '90b31e108faedfa6bbcfcc33ba05dac61e645108cfbbdc385f8dafc71fde44ae';
const cache = new URL('./.cache/bootrom_b1.bin', import.meta.url);

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

/** The boot ROM's words, from ./.cache or, the first time, from rp2040js's repository. */
export function bootrom() {
  let bytes = existsSync(cache) ? readFileSync(cache) : null;
  if (bytes === null || sha256(bytes) !== SHA256) {
    const source = execFileSync('curl', ['-fsSL', '--retry', '5', '--max-time', '60', URL_B1], { encoding: 'utf8' });
    const words = source.slice(source.indexOf('Uint32Array')).match(/0x[0-9a-f]+/g).map(Number);
    bytes = Buffer.from(new Uint32Array(words).buffer);
    if (sha256(bytes) !== SHA256) throw new Error('the boot ROM fetched is not the one expected');
    mkdirSync(new URL('./.cache/', import.meta.url), { recursive: true });
    writeFileSync(cache, bytes);
  }
  return new Uint32Array(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.length));
}
