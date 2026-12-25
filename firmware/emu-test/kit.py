#!/usr/bin/env python3
"""Tries tools/board-test on an emulated ESP32, as someone with a board would use it.

    kit.py --qemu QEMU-SYSTEM-XTENSA --kit DIR --net NET.bin [--flash]

DIR is the unpacked kit. First esptool flashes the kit's firmware into an empty emulated chip that waits
in its boot loader; then board_test.py runs on the network test's firmware (net/build.sh), answers and
all, with "Wi-Fi" on QEMU's network card.
"""
import argparse
import builtins
import getpass
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

LOADER, UPLOADS = 14343, 14242


def qemu(args, flash, serial, *more):
    return subprocess.Popen([args.qemu, "-display", "none", "-monitor", "none", "-machine", "esp32", "-drive",
                             "file=%s,if=mtd,format=raw" % flash, "-serial", serial, *more],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--qemu", required=True)
    p.add_argument("--kit", required=True)
    p.add_argument("--net", required=True)
    p.add_argument("--flash", action="store_true", help="only try the flashing")
    args = p.parse_args()
    sys.path.insert(0, args.kit)
    import board_test

    d = tempfile.mkdtemp(prefix="vein-kit-")
    blank = d + "/blank.bin"
    with open(blank, "wb") as f:
        f.write(b"\xFF" * (4 << 20))
    port = "socket://127.0.0.1:%d" % LOADER
    board_test.OPTIONS.append("--no-stub")  # QEMU runs neither esptool's faster helper
    board_test.SPEEDS[:] = [115200]         # nor other speeds

    def in_loader(what, *more):
        # The boot loader's strapping pins as holding BOOT sets them; afresh each time, as esptool cannot
        # reset a chip on a socket.
        chip = qemu(args, blank, "tcp:127.0.0.1:%d,server=on,wait=off" % LOADER, "-global", "driver=esp32.gpio,property=strap_mode,value=0x0f",
                    "-global", "driver=timer.esp32.timg,property=wdt_disable,value=true")
        time.sleep(1.5)
        try:
            return what(port, *more)
        finally:
            chip.kill()
            chip.wait()

    name = in_loader(board_test.chip_of)
    firmware = os.path.join(args.kit, "firmware", board_test.firmware_for(name))
    # The start of it: the rest is more of the same, and takes minutes at that speed.
    start = d + "/start.bin"
    with open(firmware, "rb") as f, open(start, "wb") as g:
        g.write(f.read(128 * 1024))
    in_loader(board_test.flash, start)
    with open(start, "rb") as f, open(blank, "rb") as g:
        want = f.read()
        same = g.read(len(want)) == want
    print("esptool: %s, flashed %s: %s" % (name, os.path.basename(firmware), "as it should be" if same else "NOT the same"), flush=True)
    if not same:
        return 1
    if args.flash:
        return 0

    shutil.copy(args.net, d + "/flash.bin")
    chip = qemu(args, d + "/flash.bin", "pty", "-nic", "user,model=open_eth,hostfwd=tcp:127.0.0.1:%d-:4242" % UPLOADS)
    serial = None
    while serial is None:
        line = chip.stdout.readline()
        if not line:
            raise SystemExit("QEMU did not start")
        serial = re.search(r"/dev/pts/\d+", line)
    answers = {"LED on the board": "y", "Try Wi-Fi": "", "Network name": "my network"}
    builtins.input = lambda question: next(a for q, a in answers.items() if q in question)
    getpass.getpass = lambda question: "my secret"
    sys.stdin.isatty = lambda: True
    # The board's address is one inside QEMU.
    real = board_test.socket.create_connection
    board_test.socket.create_connection = lambda to, timeout=None: real(("127.0.0.1", UPLOADS) if to[1] == 4242 else to, timeout)
    # QEMU's UART loses bytes that come faster than a cable at 115200 baud brings them.
    whole = board_test.SerialBoard.send

    def paced(self, data):
        for i in range(0, len(data), 64):
            whole(self, data[i:i + 64])
            time.sleep(0.006)

    board_test.SerialBoard.send = paced
    # No LED strip driver in QEMU.
    examples = board_test.boards.Checks.example
    board_test.boards.Checks.example = lambda self, name, *more: examples(self, "mculamp" if name == "mcuparking" else name, *more)
    report = d + "/report.txt"
    sys.argv = ["board_test.py", "--port", serial.group(0), "--no-flash", "--report", report]
    try:
        code = board_test.main()
    finally:
        chip.kill()
        chip.wait()
    with open(report, encoding="utf-8") as f:
        text = f.read()
    for part in (r"All checks passed\.", r"Wi-Fi: connects", r"wifi: connecting to \*\*\*", r"lowest free memory \d+ KB"):
        if not re.search(part, text):
            print("the report lacks %r" % part)
            code = 1
    for word in ("my network", "my secret"):
        if word in text:
            print("the report gives away %r" % word)
            code = 1
    shutil.rmtree(d, ignore_errors=True)
    print("the board test kit works" if code == 0 else "the board test kit failed")
    return code


if __name__ == "__main__":
    sys.exit(main())
