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
import io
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
    "esp32s3": ("board-esp32-s3-devkitc-1", {"psramSize": "8", "psramType": "octal"}),
    "esp32c3": ("board-esp32-c3-devkitm-1", {}),
    "esp32c6": ("board-esp32-c6-devkitc-1", {}),
}


def connect():
    """A client Wokwi has let in, or an end with what is wrong with the token (never the token itself)."""
    from wokwi_client import WokwiClientSync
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
    except Exception as e:  # WokwiError, or websockets' own as the server hangs up
        if "minute quota" in str(e):
            print("wokwi: this month's CI minutes are used up")
            sys.exit(75)  # EX_TEMPFAIL
        raise SystemExit("wokwi: Wokwi refused the token (%s). A token from https://wokwi.com/dashboard/ci starts with wok_ "
                         "and has 44 characters; this one %s and has %d%s." % (
                             e, "does" if token.startswith("wok_") else "does not", len(token),
                             ", with spaces or line breaks inside" if re.search(r"\s", token) else ""))
    print("Wokwi %s" % version, flush=True)
    return client


# What is on every board: an analyzer on the pin of ../strip's LED strip.
PARTS = {
    "analyzer": ("wokwi-logic-analyzer", {}, {"D0": "5", "GND": "GND.1"}),
}

# What the examples want on an ESP32's pins: part, attributes and its pins. Not mcuparking's HC-SR04: that
# answers 0.3 ms after it is asked, but a simulated chip runs a program several times slower than a real
# one and starts to listen after that. (On an emulated Pico it is quick enough: pico.mjs.)
MORE = {
    "led": ("wokwi-led", {"color": "red"}, {"A": "2", "C": "GND.1"}),
    "button": ("wokwi-pushbutton", {}, {"1.l": "4", "2.l": "GND.1"}),
    "servo": ("wokwi-servo", {}, {"V+": "5V", "GND": "GND.1", "PWM": "13"}),
    # An encoder is two switches that close one after the other; Wokwi's own cannot be turned from here.
    "knob_a": ("wokwi-pushbutton", {"bounce": "0"}, {"1.l": "18", "2.l": "GND.1"}),
    "knob_b": ("wokwi-pushbutton", {"bounce": "0"}, {"1.l": "19", "2.l": "GND.1"}),
    "lcd": ("wokwi-lcd1602", {"pins": "i2c"}, {"VCC": "5V", "GND": "GND.1", "SDA": "21", "SCL": "22"}),
    "clock": ("wokwi-ds1307", {}, {"5V": "5V", "GND": "GND.1", "SDA": "21", "SCL": "22"}),
}


def diagram(name, more):
    kind, attrs = BOARDS[name]
    d = {
        "version": 1, "author": "Vein", "editor": "wokwi",
        "parts": [{"type": kind, "id": "esp", "top": 0, "left": 0, "attrs": attrs}],
        "connections": [["esp:TX", "$serialMonitor:RX", "", []], ["esp:RX", "$serialMonitor:TX", "", []]],
    }
    for n, (part, (kind, attrs, pins)) in enumerate({**PARTS, **(MORE if more else {})}.items()):
        d["parts"].append({"type": kind, "id": part, "top": 200 * n, "left": 400, "attrs": attrs})
        if part == "analyzer" and more:
            pins = {**pins, "D1": MORE["servo"][2]["PWM"]}
        d["connections"] += [["%s:%s" % (part, pin), "esp:" + to, "black", []] for pin, to in pins.items()]
    return d


def changes(vcd, channel):
    """What the analyzer saw on D`channel`: (seconds, level) pairs."""
    if "$enddefinitions" not in vcd or not re.search(r"\sD%d\b" % channel, vcd):
        raise Failed("the analyzer's file starts with " + vcd[:700])
    unit = re.search(r"\$timescale\s+(\d+)\s*(\w+)", vcd)
    scale = int(unit.group(1)) * {"ns": 1e-9, "us": 1e-6, "ps": 1e-12, "ms": 1e-3, "s": 1}[unit.group(2)]
    mark = re.search(r"\$var\s+wire\s+1\s+(\S+)\s+D%d\b" % channel, vcd).group(1)
    at, seen = 0, []
    for line in vcd[vcd.index("$enddefinitions"):].splitlines():
        if line.startswith("#"):
            at = int(line[1:]) * scale
        elif line[1:].strip() == mark and line[:1] in "01":
            seen.append((at, int(line[0])))
    return seen


def pulses(seen):
    """The high pulses in it: (when, how long, until the next one or None)."""
    ups = [i for i, (_, level) in enumerate(seen[:-1]) if level == 1 and seen[i + 1][1] == 0]
    return [(seen[i][0], seen[i + 1][0] - seen[i][0], seen[k][0] - seen[i][0] if k is not None else None)
            for i, k in zip(ups, ups[1:] + [None])]


def strip_colours(seen):
    """The last whole frame a WS2812 strip got, as (red, green, blue) for each LED."""
    frames, bits = [], []
    for _, high, period in pulses(seen):
        if not 0.15e-6 < high < 1.2e-6:
            bits = []
            continue
        bits.append(1 if high > 0.55e-6 else 0)
        if period is None or period > 40e-6:
            frames.append(bits)
            bits = []
    whole = [f for f in frames if f and len(f) % 24 == 0]
    if not whole:
        raise Failed("no whole frame for the strip; their lengths in bits: %s" % sorted({len(f) for f in frames}))
    values = [int("".join(map(str, whole[-1][i:i + 8])), 2) for i in range(0, len(whole[-1]), 8)]
    return [(values[i + 1], values[i], values[i + 2]) for i in range(0, len(values), 3)]


class Board(boards.Link):
    pace = 3  # the simulation runs slower than the chip, and every answer crosses the internet

    def __init__(self, args):
        from wokwi_client.file_ops import FlashSection
        super().__init__(args.verbose)
        self.arrived = queue.Queue()
        self.client = connect()
        with open(args.flash, "rb") as f:
            image = f.read()
        self.client.upload_text("diagram.json", json.dumps(diagram(args.board, args.parts)))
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


def parts(checks, board):
    """The examples with what they are for connected."""
    client, expect = board.client, checks.expect

    def button():
        checks.run("mcutoggle")
        expect(rb"toggle: click the button[^\n]*\n", 15)
        board.drain(1)  # it sets the button up after it says so, and the simulated chip is slow
        for want, level in ((rb"toggle: on", True), (rb"toggle: off", False)):
            client.set_control("button", "pressed", 1)
            board.drain(0.3)
            client.set_control("button", "pressed", 0)
            expect(want, 5)
            if client.read_pin("esp", "2")["value"] != level:
                raise Failed("the LED's pin is not %s" % level)

    checks.check("mcutoggle: a button and an LED", button)

    def knob():
        checks.run("mcuknob")
        expect(rb"knob: turn the knob[^\n]*\n", 15)
        board.drain(0.5)
        widths = [round(high * 1e6) for _, high, _ in pulses(changes(client.read_vcd()["vcd"], 1))[-5:]]
        if any(abs(w - 1500) > 12 for w in widths):
            raise Failed("the servo at 90 degrees gets pulses of %s us" % widths)
        for _ in range(4):
            for switch, down in (("knob_a", 1), ("knob_b", 1), ("knob_a", 0), ("knob_b", 0)):
                client.set_control(switch, "pressed", down)
                board.drain(0.03)
        board.drain(0.3)
        after = round(pulses(changes(client.read_vcd()["vcd"], 1))[-3][1] * 1e6)
        if abs(abs(after - 1500) - 4 * 5 * 2000 / 180) > 15:  # four clicks of 5 degrees; 500 to 2500 us for 180
            raise Failed("after four clicks the servo gets pulses of %s us" % after)
        return "%s us, after four clicks %s us" % (widths[-1], after)

    checks.check("mcuknob: an encoder and a servo", knob)

    def lcd():
        """The LCD's two lines of 16 characters: for each, how many dots of its picture are dark."""
        from PIL import Image
        png = client.read_framebuffer_png_bytes("lcd")
        with open("lcd.png", "wb") as f:
            f.write(png)
        picture = Image.open(io.BytesIO(png)).convert("L")
        w, h = picture.size
        return [[sum(dot < 70 for dot in picture.crop((round(i * w / 16) + 1, line * h // 2 + 1, round((i + 1) * w / 16) - 1,
                                                       (line + 1) * h // 2 - 1)).getdata()) for i in range(16)] for line in (0, 1)]

    def clock():
        """2026-12-25   Fri, and 03:50:19  21.50C under it, going on."""
        checks.run("mcuclock")
        said = board.drain(3)
        if "clock: Error" in said:
            raise Failed(said)
        seen = []
        for _ in range(8):
            seen.append(lcd())
            if ["".join("#" if dots else " " for dots in line) for line in seen[-1]] != ["##########   ###", "########  ######"]:
                raise Failed("the LCD shows %s" % seen[-1])
            if seen[-1][1][:8] != seen[0][1][:8]:
                return "and it goes on"
            board.drain(1.5)
        raise Failed("the time on the LCD stands still")

    checks.check("mcuclock: a clock chip and an LCD", clock)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--board", choices=BOARDS, default="esp32")
    p.add_argument("--flash")
    p.add_argument("--wasm")
    p.add_argument("--token", action="store_true", help="only see whether Wokwi takes the token")
    p.add_argument("--only")
    p.add_argument("--parts", action="store_true", help="a button, a servo, an LCD and so on; for an ESP32's pins")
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

    if args.parts:
        parts(checks, board)
    else:
        check("mcubench: runs to the end", checks.example("mcubench", rb"bench: summary loop=[1-9]\d*k[^\n]*\n", True))

    def strip():
        """Eight colours on an LED strip, read back from the wire."""
        board.upload(example("emustrip"))
        expect(rb"strip: shown", 20)
        shown = strip_colours(changes(board.client.read_vcd()["vcd"], 0))
        if shown != [(1 << n, 255 - n, n * 17) for n in range(8)]:
            raise Failed("the strip shows %s" % shown)

    check("a WS2812 strip", strip)

    def online(name, done, *lines):
        """Runs a program that talks to servers on the internet, and looks for `lines` in what it says."""
        def body():
            mark = len(board.log)
            board.upload(example(name))
            expect(done, 90)
            report = expect(rb"C stack: \d+ KB used of \d+ KB", 15)
            said = board.log[mark:].decode(errors="replace")
            missing = [line for line in lines if not re.search(line, said)]
            if missing:
                raise Failed("no " + ", no ".join(missing))
            took = re.findall(r"^(\w+): (?:ok|200, \d+ bytes) in (\d+) ms", said, re.M)
            return "C stack %s of %s KB, lowest free memory %s KB, %s" % (
                boards.number(r"C stack: (\d+) KB", report), boards.number(r"used of (\d+) KB", report),
                boards.number(r"lowest free memory while it ran: (\d+) KB", report), ", ".join("%s %s ms" % t for t in took))
        return body

    check("MQTT and HTTP over the internet, and TLS", online(
        "emuinternet", rb"internet: done", r"mqtts: ok", r"http: 200, [1-9]\d* bytes", r"mqtt: ok"))
    # Nothing but the date is wrong with the first, so the chain up to Let's Encrypt's root holds.
    check("certificates to refuse", online(
        "emuhttps", rb"https: done", r"failed \(-\d+\): The certificate validity has expired\s*\n", r"tls expired: Error\.Io \{ code: 71",
        r"failed \(-\d+\): The certificate is not correctly signed by the trusted CA\s*\n", r"tls stranger: Error\.Io \{ code: 71"))

    chip, took = board.close()
    print("The chip ran for %.0f s, which took %.0f s." % (chip, took))
    if checks.failures:
        print("%d check(s) failed on a simulated %s" % (checks.failures, args.board))
        return 1
    print("simulated %s: all checks passed" % args.board)
    return 0


if __name__ == "__main__":
    sys.exit(main())
