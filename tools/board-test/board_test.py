#!/usr/bin/env python3
"""Tests a real ESP32 board with vein-runner, in one go, and writes down how it went.

    pip install esptool                (once; it brings pyserial with it)
    python3 board_test.py              with the board on USB and nothing else connected to it

It finds the board, puts vein-runner on it (what was on it is overwritten), uploads the example
programs and runs the checks CI runs on an emulated board, then asks whether to try your Wi-Fi. That
takes about four minutes. The result is board-report.txt: send that file, whatever it says.

    --port PORT      which port, when there are several boards
    --firmware FILE  another firmware than the one for the chip, such as vein-runner-esp32-psram.bin
    --no-flash       vein-runner is on the board already
    --no-wifi        do not ask about Wi-Fi
    --verbose        show everything the board prints

Works on Linux, macOS and Windows, from the test kit (make-kit.sh), which has the firmware and the
programs with it. Nothing else to install, Blood neither.
"""
import argparse
import getpass
import importlib.util
import os
import platform
import re
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "firmware", "emu-test")]
import board as boards  # noqa: E402

PLAIN = "vein-runner-esp32.bin"
# By how esptool names the chip. The ESP32 itself is ESP32-D0WD, ESP32-U4WDH, ESP32-PICO-D4 and the like.
FIRMWARE = ((r"ESP32-C3", "vein-runner-esp32c3.bin"), (r"ESP32-C6", "vein-runner-esp32c6.bin"),
            (r"ESP32-S3", "vein-runner-esp32s3-psram.bin"), (r"ESP32(-[DU]\d|-PICO|-S0|\b(?!-))", PLAIN))
# What the runner reports free, with Wi-Fi on, before the MQTT example starts on the emulated ESP32
# without PSRAM (kit.py), and how much of that is left at the worst moment (net/net.py), without and
# with TLS.
EMULATED_FREE, EMULATED_SPARE, EMULATED_SPARE_TLS = 152, 14, 4


def stop(message):
    raise SystemExit("board_test: " + message)


# --- the board on its cable, and over the network ---

class SerialBoard(boards.Link):
    def __init__(self, port, verbose):
        super().__init__(verbose)
        self.name = port
        self.open()

    def open(self):
        import serial
        self.port = serial.serial_for_url(self.name, 115200, timeout=0.05, do_not_open=True)
        # Not asserted, or the usual reset circuit holds the board in reset or in its boot loader.
        self.port.dtr = False
        self.port.rts = False
        self.port.open()

    def again(self, error):
        """A board on the chip's own USB port may leave the bus while it restarts: waits for it to come back."""
        try:
            self.port.close()
        except OSError:
            pass
        end = time.monotonic() + 8
        while time.monotonic() < end:
            time.sleep(0.25)
            try:
                self.open()
                self.log += b"\n(the port went away and came back)\n"
                return
            except OSError:
                pass
        raise boards.Failed("the port went away (%s)" % error)

    def read(self, seconds):
        try:
            self.port.timeout = seconds
            return self.port.read(max(1, self.port.in_waiting))
        except OSError as e:  # serial.SerialException is one
            self.again(e)
            return b""

    def send(self, data):
        try:
            self.port.write(data)
        except OSError as e:
            self.again(e)
            self.port.write(data)

    def reset(self):
        """Resets the board over RTS, as esptool does. False where there is no such line."""
        try:
            self.port.dtr = False
            self.port.rts = True
            time.sleep(0.15)
            self.port.rts = False
        except OSError:
            return False
        return True

    def close(self):
        self.port.close()


class NetworkBoard(boards.Link):
    def __init__(self, address, verbose):
        super().__init__(verbose)
        self.socket = socket.create_connection((address, 4242), 10)

    def read(self, seconds):
        self.socket.settimeout(seconds)
        try:
            return self.socket.recv(4096)
        except socket.timeout:
            return b""
        except OSError as e:
            raise boards.Failed("the connection went away (%s)" % e)

    def send(self, data):
        self.socket.settimeout(10)
        self.socket.sendall(data)

    def close(self):
        self.socket.close()


def find_port():
    from serial.tools import list_ports
    ports = [p for p in list_ports.comports() if p.vid is not None]
    if not ports:
        stop("no board on USB. Is the cable one that carries data, not just power? "
             "On Linux your user may need the dialout group: sudo usermod -aG dialout $USER, then log in again")
    if len(ports) > 1:
        stop("several USB ports; pick one with --port:\n" + "\n".join("  %s  %s" % (p.device, p.description) for p in ports))
    return ports[0].device


# --- flashing ---

OPTIONS = []                # more of esptool's own, and at what speeds to try: firmware/emu-test/kit.py
SPEEDS = [460800, 115200]  # has to change both


def esptool(port, *what, baud=None):
    command = [sys.executable, "-m", "esptool", "--port", port, *OPTIONS]
    if baud:
        command += ["--baud", str(baud)]
    done = subprocess.run(command + list(what), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    return done.returncode, done.stdout


def chip_of(port):
    code, out = esptool(port, "chip_id")
    m = re.search(r"Chip (?:is|type:)\s+(\S+[^\r\n]*)", out)
    if code != 0 or not m:
        stop("esptool cannot talk to the board on %s. Hold its BOOT button while this starts, and close other "
             "programs that use the port (a serial monitor, the Arduino IDE).\n%s" % (port, out[-600:]))
    return m.group(1).strip()


def firmware_for(chip):
    for pattern, name in FIRMWARE:
        if re.match(pattern, chip):
            return name
    stop("%s: vein-runner has no build for this chip. It runs on the ESP32, ESP32-C3, C6 and S3." % chip)


def flash(port, path):
    for baud in SPEEDS:
        code, out = esptool(port, "write_flash", "0x0", path, baud=baud)
        if code == 0:
            return
    stop("flashing failed:\n" + out[-900:])


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port")
    p.add_argument("--firmware")
    p.add_argument("--no-flash", action="store_true")
    p.add_argument("--no-wifi", action="store_true")
    p.add_argument("--only", help="only the checks with this in their name")
    p.add_argument("--report", default="board-report.txt")
    p.add_argument("--verbose", action="store_true")
    args = p.parse_args()
    if importlib.util.find_spec("serial") is None:
        stop("needs esptool and pyserial: pip install esptool")
    port = args.port or find_port()
    plain = False  # an ESP32 without PSRAM, which the emulated one is
    ask = sys.stdin.isatty()
    lines = []

    def say(line=""):
        print(line, flush=True)
        lines.append(line)

    version = "from the repository"
    if os.path.exists(os.path.join(HERE, "VERSION")):
        with open(os.path.join(HERE, "VERSION")) as f:
            version = f.read().strip()
    say("Vein board test, %s, on %s" % (version, platform.platform()))

    if not args.no_flash:
        chip = chip_of(port)
        name = args.firmware or firmware_for(chip)
        path = name if os.path.exists(name) else os.path.join(HERE, "firmware", name)
        if not os.path.exists(path):
            stop("no %s here; get the kit, or pass --firmware FILE" % name)
        say("Board: %s on %s" % (chip, port))
        if ask:
            input("%s will replace what is on this board. Enter to go on, Ctrl+C to stop. " % os.path.basename(path))
        say("Flashing %s (about 40 s)" % os.path.basename(path))
        flash(port, path)
        plain = os.path.basename(path) == PLAIN

    def program(name):
        with open(os.path.join(HERE, "programs", name + ".wasm"), "rb") as f:
            return f.read()

    def stress(*what):
        script = os.path.join(HERE, "stress_wasm.py")
        if not os.path.exists(script):
            script = os.path.join(HERE, "..", "..", "firmware", "host-test", "stress_wasm.py")
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "stress.wasm")
            subprocess.run([sys.executable, script, *what, out], check=True)
            with open(out, "rb") as f:
                return f.read()

    board = SerialBoard(port, args.verbose)
    checks = boards.Checks(board, program, stress, args.only, say)
    resets = board.reset()
    network = None
    secret = None
    try:
        checks.check("boots and runs the built-in blink", checks.boot)
        if checks.failures:
            say("Nothing more to try: the board does not start, or talks on another port.")
        else:
            checks.alone(resets)
            # The emulated ESP32 has no LED strip driver; a real one does, strip or not.
            checks.check("mcuparking: distance sensor and LED strip", checks.example("mcuparking"))
            if ask:
                seen = input("Does an LED on the board blink now? [y/n, Enter if it has none] ").strip().lower()
                say("LED blinks: %s" % (seen or "none on the board"))
            if ask and not args.no_wifi and input("Try Wi-Fi? It needs a 2.4 GHz network. [Y/n] ").strip().lower() in ("", "y", "yes", "t", "tak"):
                secret = (input("Network name: "), getpass.getpass("Password (not shown, not in the report): "))
                network = wifi(checks, secret, args.verbose, say)
    except KeyboardInterrupt:
        say("Stopped by hand.")
    finally:
        log = board.log.decode(errors="replace")
        board.close()

    say()
    say("%d check(s) failed." % checks.failures if checks.failures else "All checks passed.")
    if network:
        verdict(network, plain, say)
    with open(args.report, "w", encoding="utf-8") as f:
        text = "\n".join(lines) + "\n\n--- everything the board printed ---\n" + log.replace("\r", "")
        if secret:  # the runner logs the network's name
            for word in sorted(secret, key=len, reverse=True):
                if word:
                    text = text.replace(word, "***")
        f.write(text)
    print("The report is in %s" % os.path.abspath(args.report))
    return 1 if checks.failures else 0


def wifi(checks, secret, verbose, say):
    """Connects the board, uploads to it over the network; the free memory it had then, in KB."""
    board = checks.board
    found = {}

    def joins():
        name, password = (word.encode() for word in secret)
        board.send(b"VEIW" + bytes([len(name)]) + name + bytes([len(password)]) + password)
        line = checks.expect(rb"wifi: (connected, [^\n]*|could not connect[^\n]*)\n", 30).strip().splitlines()[-1]
        m = re.search(r"connected, ([\d.]+)", line)
        if not m:
            raise boards.Failed("the board did not get on the network: name, password, or a 5 GHz-only network?")
        found["address"] = m.group(1)
        start = checks.expect(rb"starting the program: [^\n]*\n", 15)
        found["free"] = boards.number(r"program: (\d+) KB free", start)
        found["psram"] = "PSRAM" in start
        return "%d KB free with Wi-Fi on" % found["free"]

    def over_the_network():
        link = NetworkBoard(found["address"], verbose)
        try:
            link.upload(checks.program("mcubench"))
            if link.until(rb"bench: summary [^\n]*\n", 40) is None:
                raise boards.Failed("no output over the network")
        finally:
            link.close()

    def stays():
        """Half a minute of an ordinary program with the radio on, and an upload over USB after it."""
        checks.run("mcutoggle")
        board.drain(30)
        report = checks.blink()
        return "lowest free memory %s KB" % boards.number(r"lowest free memory while it ran: (\d+) KB", report)

    checks.check("Wi-Fi: connects", joins)
    if "address" not in found:
        return None
    checks.check("an upload over Wi-Fi", over_the_network)
    checks.check("thirty seconds with Wi-Fi on", stays)
    return found


def verdict(found, plain, say):
    """Whether the MQTT examples should fit, from how this board's Wi-Fi compares with the emulated one."""
    if not plain or found["psram"]:
        return
    less = EMULATED_FREE - found["free"]
    say("Free with Wi-Fi on: %d KB; the emulated ESP32 has %d." % (found["free"], EMULATED_FREE))
    for what, spare in (("The MQTT example", EMULATED_SPARE), ("MQTT over TLS", EMULATED_SPARE_TLS)):
        left = spare - less
        if left >= 4:
            say("%s should fit, with about %d KB to spare." % (what, left))
        else:
            say("%s will probably not fit: it is about %d KB short." % (what, 4 - left))


if __name__ == "__main__":
    sys.exit(main())
