#!/usr/bin/env python3
"""Tries tools/board-test on an emulated Pico, as someone with one would use it.

    pico-kit.py --kit DIR

DIR is the unpacked kit, with vein-runner-pico.uf2 in it. The Pico starts in its boot loader, which is a
drive; board_test.py copies the firmware there and runs its checks over "USB", answers and all.
"""
import argparse
import builtins
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
USB = 15242


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--kit", required=True)
    args = p.parse_args()
    sys.path.insert(0, args.kit)
    import board_test

    d = tempfile.mkdtemp(prefix="vein-pico-")
    drive = d + "/RPI-RP2"
    os.mkdir(drive)
    with open(drive + "/INFO_UF2.TXT", "w") as f:
        f.write("UF2 Bootloader v3.0\r\nModel: Raspberry Pi RP2\r\nBoard-ID: RPI-RP2\r\n")
    pico = subprocess.Popen(["node", HERE + "/pico-serve.mjs", drive, str(USB)])
    port = "socket://127.0.0.1:%d" % USB

    class Socket:
        vid, pid, device, description = board_test.PICO_USB, 0x000A, port, "an emulated Pico"

    found = board_test.glob.glob
    board_test.glob.glob = lambda pattern: [drive] if pattern == "/media/*/*" else found(pattern)
    # It is on USB once its boot loader is gone.
    board_test.usb_ports = lambda: [] if pico_waits() else [Socket]

    def pico_waits():
        import socket
        try:
            socket.create_connection(("127.0.0.1", USB), 1).close()
            time.sleep(0.5)
            return False
        except OSError:
            return True

    # The emulated Pico is several times slower than one on a desk.
    board_test.boards.Link.pace = 6

    def unplug(self):
        self.port.close()
        time.sleep(1)
        self.open()
        return True

    board_test.PicoBoard.reset = unplug
    answers = {"one with Wi-Fi": "", "will replace": "", "LED on the board": "y"}
    builtins.input = lambda question: next(a for q, a in answers.items() if q in question)
    sys.stdin.isatty = lambda: True
    report = d + "/report.txt"
    sys.argv = ["board_test.py", "--report", report]
    try:
        code = board_test.main()
    finally:
        pico.kill()
        pico.wait()
    with open(report, encoding="utf-8") as f:
        text = f.read()
    for part in (r"Board: Raspberry Pi Pico\n", r"Copying vein-runner-pico\.uf2", r"All checks passed\.", r"a saved program survives a reset"):
        if not re.search(part, text):
            print("the report lacks %r" % part)
            code = 1
    shutil.rmtree(d, ignore_errors=True)
    print("the board test kit works on a Pico" if code == 0 else "the board test kit failed on a Pico")
    return code


if __name__ == "__main__":
    sys.exit(main())
