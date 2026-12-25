#!/usr/bin/env python3
"""Runs the real vein-runner firmware on a chip simulated by Wokwi (https://wokwi.com), which has what
QEMU lacks: a Wi-Fi radio, the LED strip driver, and parts somebody else modelled.

    wokwi.py --board esp32|esp32s3|esp32c3|esp32c6 --flash MERGED.bin --wasm DIR
             [--only NAME] [--minutes N] [--verbose]

Needs a Wokwi CI token in WOKWI_CLI_TOKEN and `pip install wokwi-client`. The simulation runs on Wokwi's
computers and counts against the account's CI minutes; --minutes is a hard stop. The chip gets on the
internet through Wokwi's public gateway, which is watched, so nothing private goes over it: the
programs talk to servers that are there for tests, on a topic of their own.
"""
import argparse
import json
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import board as boards  # noqa: E402

STRESS = os.path.join(HERE, "..", "host-test", "stress_wasm.py")
Failed = boards.Failed

# Wokwi's part for each chip and its attributes.
BOARDS = {
    "esp32": ("board-esp32-devkit-c-v4", {}),
    "esp32s3": ("board-esp32-s3-devkitc-1", {"flashSize": "8", "psramSize": "8", "psramType": "octal"}),
    "esp32c3": ("board-esp32-c3-devkitm-1", {}),
    "esp32c6": ("board-esp32-c6-devkitc-1", {}),
}


def connect():
    """A client Wokwi has let in, or an end with what is wrong with the token (never the token itself)."""
    from wokwi_client import WokwiClientSync
    from wokwi_client.exceptions import WokwiError
    raw = os.environ.get("WOKWI_CLI_TOKEN", "")
    token = raw.strip()
    if not token:
        raise SystemExit("wokwi: no WOKWI_CLI_TOKEN")
    client = WokwiClientSync(token)
    version = client.connect().get("version")
    try:
        for _ in range(4):  # it takes the first commands before it has looked at the token
            client.upload_text("hello.txt", "hello")
            time.sleep(1)
    except (WokwiError, RuntimeError) as e:
        raise SystemExit("wokwi: Wokwi refused the token (%s). A token from https://wokwi.com/dashboard/ci starts with wok_ "
                         "and has 44 characters; this one %s and has %d%s." % (
                             e, "does" if token.startswith("wok_") else "does not", len(token),
                             ", with spaces or line breaks inside" if re.search(r"\s", token) else ""))
    print("Wokwi %s" % version, flush=True)
    return client


def diagram(name):
    kind, attrs = BOARDS[name]
    return {
        "version": 1, "author": "Vein", "editor": "wokwi",
        "parts": [{"type": kind, "id": "esp", "top": 0, "left": 0, "attrs": attrs}],
        "connections": [["esp:TX", "$serialMonitor:RX", "", []], ["esp:RX", "$serialMonitor:TX", "", []]],
    }


class Board(boards.Link):
    pace = 3  # the simulation runs slower than the chip, and every answer crosses the internet

    def __init__(self, args):
        from wokwi_client.file_ops import FlashSection
        super().__init__(args.verbose)
        self.arrived = queue.Queue()
        self.client = connect()
        with open(args.flash, "rb") as f:
            image = f.read()
        self.client.upload_text("diagram.json", json.dumps(diagram(args.board)))
        self.client.upload("flash.bin", image.rstrip(b"\xff"))
        inner = self.client._async_client._transport
        inner.add_event_listener("serial-monitor:data", lambda e: self.arrived.put(bytes(e["payload"]["bytes"])))
        self.client.start_simulation(firmware=[FlashSection(0, "flash.bin")], flash_size=len(image) >> 20, pause=True)
        self.client._call(inner.request("serial-monitor:listen", {}))
        self.started = time.time()
        self.client.resume_simulation()

    def read(self, seconds):
        got = b""
        try:
            got += self.arrived.get(timeout=seconds)
            while True:
                got += self.arrived.get_nowait()
        except queue.Empty:
            return got

    def send(self, data):
        self.client.serial_write(bytes(data))

    def reset(self):
        self.client.restart_simulation()

    def close(self):
        """Stops the simulation; seconds the chip has lived, and seconds that took."""
        took = time.time() - self.started
        self.client.pause_simulation()
        chip = self.client.last_pause_nanos / 1e9
        self.client.disconnect()
        return chip, took


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--board", choices=BOARDS, default="esp32")
    p.add_argument("--flash")
    p.add_argument("--wasm")
    p.add_argument("--token", action="store_true", help="only see whether Wokwi takes the token")
    p.add_argument("--only")
    p.add_argument("--minutes", type=float, default=8)
    p.add_argument("--verbose", action="store_true")
    args = p.parse_args()
    if args.token:
        connect().disconnect()
        return 0
    if not args.flash or not args.wasm:
        p.error("needs --flash and --wasm")

    def out_of_time():
        print("wokwi: stopped after %g minutes" % args.minutes, flush=True)
        os._exit(1)

    watchdog = threading.Timer(args.minutes * 60, out_of_time)
    watchdog.daemon = True
    watchdog.start()

    def example(name):
        with open(os.path.join(args.wasm, name + ".wasm"), "rb") as f:
            return f.read()

    def stress(*what):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "stress.wasm")
            subprocess.run([sys.executable, STRESS, *what, out], check=True)
            with open(out, "rb") as f:
                return f.read()

    board = Board(args)
    checks = boards.Checks(board, example, stress, args.only)
    check, expect = checks.check, checks.expect

    check("boots and runs the built-in blink", checks.boot)

    def joins():
        board.send(b"VEIW\x0bWokwi-GUEST\x00")
        line = expect(rb"wifi: (connected, [^\n]*|could not connect[^\n]*)\n", 40).strip().splitlines()[-1]
        if "connected, " not in line:
            raise Failed(line)
        start = expect(rb"starting the program: [^\n]*\n", 15)
        expect(rb"Hello from Blood!", 15)
        return "%s; %s" % (line[line.find("connected"):], start[start.find("program: ") + 9:].strip())

    check("Wi-Fi: joins an open network", joins)

    def internet():
        """HTTP, MQTT and both over TLS, to servers on the internet; and no TLS with the wrong ones."""
        mark = len(board.log)
        board.upload(example("emuinternet"))
        expect(rb"internet: done", 180)
        said = board.log[mark:].decode(errors="replace")
        wrong = [w for w in (r"http: \d+, [1-9]\d* bytes", r"23 bytes back[^$]*mqtt: ok", r"https: \d+, [1-9]\d* bytes",
                             r"tls expired: Error", r"tls stranger: Error", r"mqtts: ok") if not re.search(w, said)]
        if wrong:
            raise Failed("no " + ", no ".join(wrong))
        report = expect(rb"lowest free memory while it ran: \d+ KB", 15)
        return "C stack %s of %s KB, lowest free memory %s KB" % (
            boards.number(r"C stack: (\d+) KB", report), boards.number(r"used of (\d+) KB", report),
            boards.number(r"lowest free memory while it ran: (\d+) KB", report))

    check("the internet: HTTP, MQTT, TLS", internet)

    chip, took = board.close()
    print("The chip ran for %.0f s, which took %.0f s." % (chip, took))
    if checks.failures:
        print("%d check(s) failed on a simulated %s" % (checks.failures, args.board))
        return 1
    print("simulated %s: all checks passed" % args.board)
    return 0


if __name__ == "__main__":
    sys.exit(main())
