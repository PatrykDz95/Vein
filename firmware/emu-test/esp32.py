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
import subprocess
import sys
import tempfile
import time
import tty

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import board  # noqa: E402

STRESS = os.path.join(HERE, "..", "host-test", "stress_wasm.py")


class Board(board.Link):
    """One emulated board: its flash file lives as long as the object, across resets."""

    def __init__(self, args, work):
        super().__init__(args.verbose)
        self.gap = 0.006  # after every 64 bytes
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

    def read(self, seconds):
        ready, _, _ = select.select([self.fd], [], [], seconds)
        if not ready:
            return b""
        try:
            return os.read(self.fd, 4096)
        except OSError:
            return b""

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
            time.sleep(self.gap)

    def slow_down(self):  # on a busy computer, that is
        self.gap = min(self.gap * 2, 0.03)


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

    # Not mcuparking: QEMU has no RMT, the peripheral that drives LED strips, and the core waits for
    # it. pico.mjs checks a strip's waveform.
    emulated = Board(args, work)
    checks = board.Checks(emulated, example, stress, args.only)
    checks.check("boots and runs the built-in blink", checks.boot)
    checks.alone()
    failures = checks.failures
    emulated.close()
    shutil.rmtree(work, ignore_errors=True)
    if failures:
        print("%d check(s) failed on %s" % (failures, args.machine))
        return 1
    print("emulated %s: all checks passed" % args.machine)
    return 0


if __name__ == "__main__":
    sys.exit(main())
