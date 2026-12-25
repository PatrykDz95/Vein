#!/usr/bin/env python3
"""Runs the real vein-runner firmware on an emulated ESP32 (Espressif's QEMU) and checks it.

    esp32.py --qemu QEMU-SYSTEM-BINARY --machine esp32|esp32s3|esp32c3 --flash MERGED.bin --wasm DIR
             [--only NAME] [--psram MB] [--verbose]

MERGED.bin is what arduino-cli leaves as vein-runner.ino.merged.bin, built with FlashMode=dio: with
qio, QEMU's flash reads come back one byte off (its own core dump check trips over that too).
DIR holds the examples as mcublink.wasm, mcubench.wasm and so on (tools/build-mcu.sh).

The programs go over the emulated serial port with the uploader's protocol, at the pace of a
115200 baud line: given bytes faster than any cable could, QEMU's UART loses one now and then.
"""
import argparse
import json
import os
import re
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import tty
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
STRESS = os.path.join(HERE, "..", "host-test", "stress_wasm.py")


class Board:
    """One emulated board: its flash file lives as long as the object, across resets."""

    def __init__(self, args, work):
        self.verbose = args.verbose
        self.log = b""     # everything it ever printed
        self.buf = b""     # what the tests have not looked at yet
        self.flash = os.path.join(work, "flash.bin")
        shutil.copy(args.flash, self.flash)
        self.qmp_path = os.path.join(work, "qmp")
        cmd = [args.qemu, "-display", "none", "-monitor", "none", "-machine", args.machine,
               "-drive", "file=%s,if=mtd,format=raw" % self.flash, "-serial", "pty",
               "-qmp", "unix:%s,server=on,wait=off" % self.qmp_path]
        if args.psram:
            cmd += ["-m", "%dM" % args.psram]
            if args.machine == "esp32s3":
                cmd += ["-global", "driver=ssi_psram,property=is_octal,value=true"]
        cmd += getattr(args, "extra", [])  # net/net.py: a network card
        self.qemu = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        said = ""
        while True:
            line = self.qemu.stdout.readline()
            said += line
            if not line:
                raise SystemExit("QEMU did not start: %s\n%s" % (" ".join(cmd), said))
            m = re.search(r"(/dev/pts/\d+)", line)
            if m:
                break
        self.fd = os.open(m.group(1), os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)

    def close(self):
        self.qemu.kill()
        self.qemu.wait()
        os.close(self.fd)

    def pump(self, seconds):
        ready, _, _ = select.select([self.fd], [], [], seconds)
        if ready:
            try:
                got = os.read(self.fd, 4096)
            except OSError:
                got = b""
            self.buf += got
            self.log += got
            if self.verbose:
                sys.stderr.write(got.decode(errors="replace"))

    def until(self, pattern, seconds):
        """What the board prints up to and with `pattern`, or None if that takes too long."""
        end = time.time() + seconds
        while True:
            m = re.search(pattern, self.buf)
            if m:
                out, self.buf = self.buf[:m.end()], self.buf[m.end():]
                return out.decode(errors="replace")
            if time.time() > end:
                return None
            self.pump(0.05)

    def drain(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            self.pump(0.05)
        out, self.buf = self.buf, b""
        return out.decode(errors="replace")

    def reset(self):
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(self.qmp_path)
            f = s.makefile("rw")
            f.readline()
            for command in ("qmp_capabilities", "system_reset"):
                f.write(json.dumps({"execute": command}) + "\n")
                f.flush()
                f.readline()

    def send(self, data):
        for i in range(0, len(data), 64):
            os.write(self.fd, data[i:i + 64])
            time.sleep(0.006)

    def upload_once(self, program):
        self.send(b"VEIN\x01" + struct.pack("<II", len(program), zlib.crc32(program)))
        answer = self.until(rb"READY\r?\n|ERR[^\n]*\n", 4)
        if answer is None or "ERR" in answer:
            return "header: %r" % answer
        for at in range(0, len(program), 256):
            self.send(program[at:at + 256])
            if self.until(rb"\.", 2.5) is None:
                self.drain(2.5)  # the board gives up too, and says so
                return "no answer at byte %d" % at
        answer = self.until(rb"OK \d+\r?\n|ERR[^\n]*\n", 10)
        return None if answer and "OK" in answer else "end: %r" % answer

    def upload(self, program):
        why = None
        for _ in range(4):
            why = self.upload_once(program)
            if why is None:
                return
        raise Failed("upload failed four times, last: " + why)


class Failed(Exception):
    pass


def number(pattern, text):
    m = re.search(pattern, text or "")
    return int(m.group(1)) if m else None


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--qemu", required=True)
    p.add_argument("--machine", default="esp32")
    p.add_argument("--flash", required=True)
    p.add_argument("--wasm", required=True)
    p.add_argument("--psram", type=int, default=0)
    p.add_argument("--only")
    p.add_argument("--verbose", action="store_true")
    args = p.parse_args()
    work = tempfile.mkdtemp(prefix="vein-emu-")

    def example(name):
        with open(os.path.join(args.wasm, name + ".wasm"), "rb") as f:
            return f.read()

    def stress(*what):
        out = os.path.join(work, "stress.wasm")
        subprocess.run([sys.executable, STRESS, *what, out], check=True)
        with open(out, "rb") as f:
            return f.read()

    board = Board(args, work)
    failures = 0
    READY = rb"vein-runner \S+ ready: ABI \d+[^\n]*\n"

    def check(name, body):
        nonlocal failures
        if args.only and args.only not in name:
            return
        before = len(board.log)
        try:
            note = body()
            # Not before the runner is up: QEMU now and then trips over the second core's start, in
            # ESP-IDF's call_start_cpu1, and the board restarts by itself.
            up = board.log.find(b"vein-runner ")
            panic = re.search(rb"Guru Meditation[^\n]*|Stack canary[^\n]*|assert failed[^\n]*|CORRUPT HEAP[^\n]*",
                              board.log[max(before, up):])
            if panic:
                raise Failed("the board crashed: " + panic.group(0).decode(errors="replace"))
            print("ok    %-34s %s" % (name, note or ""), flush=True)
        except Failed as e:
            failures += 1
            print("FAIL  %-34s %s" % (name, e), flush=True)
            print("      the board printed: ..." + board.log[before:][-900:].decode(errors="replace"), flush=True)

    def expect(pattern, seconds):
        got = board.until(pattern, seconds)
        if got is None:
            raise Failed("no %r within %d s" % (pattern.decode(), seconds))
        return got

    def boot():
        line = expect(READY, 30).strip().splitlines()[-1]
        expect(rb"Hello from Blood!", 15)
        return line

    check("boots and runs the built-in blink", boot)

    figures = []

    def program(name, says, ends):
        """Uploads an example over whatever runs, and reads what it says and what it used."""
        def body():
            board.upload(example(name))
            start = expect(rb"starting the program: [^\n]*\n", 10)
            if says:
                expect(says, 45)
            if ends:
                report = expect(rb"C stack: \d+ KB used of \d+ KB", 30) + board.drain(0.5)
            else:
                board.drain(1.5)
                mark = len(board.log)
                board.upload(example("mcublink"))  # stops it, and the runner reports on it
                expect(rb"Hello from Blood!", 15)
                report = board.log[mark:].decode(errors="replace")
            used = number(r"C stack: (\d+) KB", report)
            low = number(r"lowest free memory while it ran: (\d+) KB", report)
            size = number(r"used of (\d+) KB", report)
            if used is None:
                raise Failed("no report on the program: %r" % report)
            if used + 8 > size:
                raise Failed("C stack nearly full: %d of %d KB" % (used, size))
            figures.append((name, used, low))
            free = number(r"program: (\d+) KB free", start)
            extra = re.search(r"had (\d+) KB of memory", report)
            return "C stack %d of %d KB, free %s KB, lowest %s KB%s" % (
                used, size, free, low, ", memory %s KB" % extra.group(1) if extra else "")
        return body

    check("mcubench: runs to the end", program("mcubench", rb"bench: summary loop=[1-9]\d*k calls=[1-9]\d*k", True))
    check("mcuweather: no sensor, says so", program("mcuweather", rb"no BME280 at 0x76 or 0x77", True))
    check("mculamp", program("mculamp", None, False))
    check("mcutoggle", program("mcutoggle", rb"toggle: [^\n]*\n", False))
    # Not mcuparking: QEMU has no RMT, the peripheral that drives LED strips, and the core waits for
    # it. firmware/emu-test/pico.mjs checks a strip's waveform.
    check("mcuknob: PWM and pulse counter", program("mcuknob", rb"knob: turn the knob[^\n]*\n", False))
    check("mcuclock: no clock chip", program("mcuclock", rb"clock: [^\n]*\n", True))
    check("mcunet: no network, says so", program("mcunet", rb"mqtt: no Wi-Fi", True))

    def frequencies():
        board.upload(stress("pwm", "4"))
        got = expect(rb"vein_main returned \d+", 15)
        if number(r"returned (\d+)", got) != 0:
            raise Failed("the board refused PWM at " + got.split()[-1] + " Hz")

    check("PWM from 5 Hz to 100 kHz, fully on", frequencies)

    def repeated():
        """Ten programs one after another: what they leave behind must not add up."""
        free = []
        for i in range(10):
            board.upload(example(("mcuknob", "mcuweather", "mcublink", "mculamp", "mcutoggle")[i % 5]))
            line = expect(rb"starting the program: [^\n]*\n", 15)
            free.append((number(r"program: (\d+) KB free", line), number(r"largest block (\d+) KB", line)))
            board.drain(1.0)
        same = [f for i, f in enumerate(free) if i % 5 == 2]  # the same program before each of these
        if same[0][0] - same[-1][0] > 1 or same[0][1] - same[-1][1] > 2:
            raise Failed("memory shrinks: (free, largest block) %s" % free)
        return "free %d KB, largest block %d KB, before and after" % same[-1]

    check("ten uploads in a row, no leak", repeated)

    def saved():
        board.upload(example("mcubench"))
        expect(rb"bench: summary", 30)
        board.drain(0.5)
        board.reset()
        expect(READY, 30)
        expect(rb"loaded the saved program", 15)
        expect(rb"bench: summary", 30)

    check("a saved program survives a reset", saved)

    def refused():
        board.upload(stress("badload"))
        got = expect(rb"vein: load: [^\n]*\n", 15).strip().splitlines()[-1]
        board.upload(example("mcublink"))
        expect(rb"Hello from Blood!", 15)
        return got

    check("a program that cannot load", refused)

    def straight():
        board.upload(stress("straight", "5000"))
        expect(rb"vein_main returned 157276", 30)

    check("5000 operations in a row", straight)

    def recursion():
        board.upload(stress("recurse", "3000", "40"))
        got = expect(rb"vein: out of (C|wasm3) stack[^\n]*\n", 30).strip().splitlines()[-1]
        board.upload(example("mcublink"))
        expect(rb"Hello from Blood!", 15)
        return got

    check("runaway recursion stops cleanly", recursion)

    board.close()
    shutil.rmtree(work, ignore_errors=True)
    if failures:
        print("%d check(s) failed on %s" % (failures, args.machine))
        return 1
    print("emulated %s: all checks passed" % args.machine)
    return 0


if __name__ == "__main__":
    sys.exit(main())
