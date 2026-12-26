// An emulated Pico to use like one on a cable, for tools/board-test (pico-kit.py):
//
//   node pico-serve.mjs DIR PORT
//
// DIR is its boot loader's drive: a .uf2 file copied there starts it, and goes, as on a Pico. What it
// prints on USB comes out of TCP port PORT, and what is sent there goes to it. The board is unplugged
// when the connection closes and starts afresh with the next one.
import { existsSync, readdirSync, readFileSync, unlinkSync } from 'node:fs';
import { createServer } from 'node:net';
import { join } from 'node:path';
import { flashFromUf2, PicoBoard } from './pico-board.mjs';

const [dir, port] = process.argv.slice(2);
const pause = (ms) => new Promise((done) => setTimeout(done, ms));

let flash = null;
while (!flash) {
  await pause(100);
  const file = existsSync(dir) && readdirSync(dir).find((name) => name.endsWith('.uf2'));
  if (!file) continue;
  await pause(300); // for the copying to end
  flash = flashFromUf2(readFileSync(join(dir, file)));
  unlinkSync(join(dir, file));
}

createServer(async (cable) => {
  let board = new PicoBoard(flash);
  let coming = [];
  let plugged = true;
  cable.on('data', (bytes) => coming.push(bytes));
  cable.on('close', () => (plugged = false));
  cable.on('error', () => (plugged = false));
  while (plugged) {
    for (const bytes of coming.splice(0)) board.send(bytes);
    const began = Date.now();
    board.run(20);
    if (board.failure) {
      cable.end(`the emulated Pico: ${board.failure}\n`);
      break;
    }
    if (board.output) cable.write(Buffer.from(board.take(), 'latin1'));
    // No faster than a real one, or programs seem to end before they start.
    await pause(Math.max(0, 20 - (Date.now() - began)));
  }
}).listen(Number(port), '127.0.0.1');
