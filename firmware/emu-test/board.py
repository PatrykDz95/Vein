"""A board that runs vein-runner, on whatever link: the upload protocol, and checks that any of them
should pass. esp32.py runs them on an emulated ESP32, tools/board-test on one you can hold."""
import re
import struct
import sys
import time
import zlib


class Failed(Exception):
    pass


class Link:
    """What a board prints and is sent. A subclass has read(seconds), which returns what arrived within
    that time, if anything, and send(data)."""

    pace = 1  # how many times longer than on a real board things may take
    lowest_pwm = 5  # Hz
    starts_heard = True  # what it prints as it starts arrives here

    def __init__(self, verbose=False):
        self.verbose = verbose
        self.log = b""     # everything it ever printed
        self.buf = b""     # what the tests have not looked at yet

    def pump(self, seconds):
        got = self.read(seconds)
        self.buf += got
        self.log += got
        if self.verbose:
            sys.stderr.write(got.decode(errors="replace"))

    def until(self, pattern, seconds):
        """What the board prints up to and with `pattern`, or None if that takes too long."""
        end = time.time() + seconds * self.pace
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

    def slow_down(self):
        """Called after an upload that failed: a link that sends too fast for the other end can do better."""

    def upload(self, program):
        why = None
        for _ in range(4):
            why = self.upload_once(program)
            if why is None:
                return
            self.slow_down()
        raise Failed("upload failed four times, last: " + why)


def number(pattern, text):
    m = re.search(pattern, text or "")
    return int(m.group(1)) if m else None




class Checks:
    """Runs named checks on a board and prints how each went."""

    READY = rb"vein-runner \S+ ready: ABI \d+[^\n]*\n"

    def __init__(self, board, program, stress=None, only=None, say=lambda line: print(line, flush=True)):
        self.board = board
        self.program = program  # name -> the bytes of a built example
        self.stress = stress    # what stress_wasm.py is asked for -> the bytes
        self.only = only
        self.say = say
        self.failures = 0

    def check(self, name, body):
        if self.only and self.only not in name:
            return
        board, before = self.board, len(self.board.log)
        try:
            note = body()
            # Not before the runner is up: QEMU now and then trips over the second core's start, in
            # ESP-IDF's call_start_cpu1, and the board restarts by itself.
            up = board.log.find(b"vein-runner ")
            panic = re.search(rb"Guru Meditation[^\n]*|Stack canary[^\n]*|assert failed[^\n]*|CORRUPT HEAP[^\n]*",
                              board.log[max(before, up):])
            if panic:
                raise Failed("the board crashed: " + panic.group(0).decode(errors="replace").strip())
            self.say("ok    %-38s %s" % (name, note or ""))
        except (Failed, OSError) as e:  # OSError: a network that keeps this computer from the board, say
            self.failures += 1
            self.say("FAIL  %-38s %s" % (name, e))
            self.say("      the board printed: ..." + board.log[before:][-1500:].decode(errors="replace"))

    def expect(self, pattern, seconds):
        got = self.board.until(pattern, seconds)
        if got is None:
            raise Failed("no %r within %d s" % (pattern.decode(), seconds))
        return got

    def run(self, name):
        self.board.upload(self.program(name))

    def blink(self):
        """Stops whatever runs with an upload of mcublink; what the runner said about it."""
        mark = len(self.board.log)
        self.run("mcublink")
        self.expect(rb"Hello from Blood!", 15)
        return self.board.log[mark:].decode(errors="replace")

    # --- checks that need nothing connected to the board ---

    def boot(self):
        line = self.expect(self.READY, 30).strip().splitlines()[-1]
        self.expect(rb"Hello from Blood!", 15)
        return line

    def answers(self):
        """For a board that nobody can reset from here: it may have started long before anyone listened."""
        line = self.board.until(self.READY, 4)
        self.blink()
        return line.strip().splitlines()[-1] if line else ""

    def example(self, name, says=None, ends=False):
        """Uploads an example over whatever runs, and reads what it says and what it used."""
        def body():
            self.run(name)
            start = self.expect(rb"starting the program: [^\n]*\n", 10)
            said = self.expect(says, 45) if says else ""
            if ends and "BME280 and display found" not in said and "BME280 found" not in said:
                report = self.expect(rb"C stack: \d+ KB used of \d+ KB", 30) + self.board.drain(0.5)
            else:
                self.board.drain(1.5)
                report = self.blink()
            used = number(r"C stack: (\d+) KB", report)
            low = number(r"lowest free memory while it ran: (\d+) KB", report)
            size = number(r"used of (\d+) KB", report)
            if used is None:
                raise Failed("no report on the program: %r" % report)
            if used + 8 > size:
                raise Failed("C stack nearly full: %d of %d KB" % (used, size))
            free = number(r"program: (\d+) KB free", start)
            extra = re.search(r"had (\d+) KB of memory", report)
            speed = re.search(r"bench: summary ([^\r\n]*)", said + report)
            return "C stack %d of %d KB, free %s KB, lowest %s KB%s%s" % (
                used, size, free, low, ", memory %s KB" % extra.group(1) if extra else "", ", " + speed.group(1) if speed else "")
        return body

    def examples(self):
        for title, name, says, ends in (
                ("mcubench: runs to the end", "mcubench", rb"bench: summary loop=[1-9]\d*k calls=[1-9]\d*k[^\n]*\n", True),
                ("mcuweather: looks for its sensor", "mcuweather", rb"no BME280 at 0x76 or 0x77|weather: BME280 [^\n]*found[^\n]*\n", True),
                ("mculamp", "mculamp", None, False),
                ("mcutoggle", "mcutoggle", rb"toggle: [^\n]*\n", False),
                ("mcuknob: PWM and pulse counter", "mcuknob", rb"knob: turn the knob[^\n]*\n", False),
                ("mcuclock: no clock chip", "mcuclock", rb"clock: [^\n]*\n", True),
                ("mcunet: no network, says so", "mcunet", rb"mqtt: no Wi-Fi", True)):
            if name == "mcunet" and b"wifi: connected" in self.board.log:
                self.say("skip  %-38s the board has Wi-Fi settings and is on that network" % title)
                continue
            self.check(title, self.example(name, says, ends))

    def frequencies(self):
        self.board.upload(self.stress("pwm", "4", str(self.board.lowest_pwm)))
        got = self.expect(rb"vein_main returned \d+", 15)
        if number(r"returned (\d+)", got) != 0:
            raise Failed("the board refused PWM at " + got.split()[-1] + " Hz")

    def repeated(self):
        """Ten programs one after another: what they leave behind must not add up."""
        free = []
        for i in range(10):
            self.run(("mcuknob", "mcuweather", "mcublink", "mculamp", "mcutoggle")[i % 5])
            line = self.expect(rb"starting the program: [^\n]*\n", 15)
            all_of_it = number(r"program: (\d+) KB free", line)
            free.append((all_of_it, number(r"largest block (\d+) KB", line) or all_of_it))  # a Pico says no more
            self.board.drain(1.0)
        same = [f for i, f in enumerate(free) if i % 5 == 2]  # the same program before each of these
        if same[0][0] - same[-1][0] > 1 or same[0][1] - same[-1][1] > 2:
            raise Failed("memory shrinks: (free, largest block) %s" % free)
        return "free %d KB, largest block %d KB, before and after" % same[-1]

    def kept(self):
        """The same where the start may go unheard: a program that says something all the time."""
        self.board.upload(self.stress("chatter"))
        self.expect(rb"vein: still here", 15)
        self.board.reset()
        self.expect(rb"vein: still here", 30)

    def saved(self):
        self.run("mcubench")
        self.expect(rb"bench: summary", 30)
        self.board.drain(0.5)
        self.board.reset()
        self.expect(self.READY, 30)
        self.expect(rb"loaded the saved program", 15)
        self.expect(rb"bench: summary", 30)

    def refused(self):
        self.board.upload(self.stress("badload"))
        got = self.expect(rb"vein: load: [^\n]*\n", 15).strip().splitlines()[-1]
        self.blink()
        return got

    def straight(self):
        self.board.upload(self.stress("straight", "5000"))
        self.expect(rb"vein_main returned 157276", 30)

    def nested(self):
        """Nearly as many blocks inside one another as wasm3 takes, in vein_main itself."""
        mark = len(self.board.log)
        self.board.upload(self.stress("nested", "120"))
        self.expect(rb"vein_main returned 7", 30)
        self.board.drain(0.5)
        report = self.board.log[mark:].decode(errors="replace").split("returned 7")[-1]
        return "C stack %s of %s KB" % (number(r"C stack: (\d+) KB", report), number(r"used of (\d+) KB", report))

    def recursion(self):
        self.board.upload(self.stress("recurse", "3000", "40"))
        got = self.expect(rb"vein: out of (C|wasm3) stack[^\n]*\n", 30).strip().splitlines()[-1]
        self.blink()
        return got

    def alone(self, resets=True):
        """All of them."""
        self.examples()
        self.check("PWM from %d Hz to 100 kHz, fully on" % self.board.lowest_pwm, self.frequencies)
        self.check("ten uploads in a row, no leak", self.repeated)
        if resets:
            self.check("a saved program survives a reset", self.saved if self.board.starts_heard else self.kept)
        self.check("a program that cannot load", self.refused)
        self.check("5000 operations in a row", self.straight)
        self.check("120 blocks inside one another", self.nested)
        self.check("runaway recursion stops cleanly", self.recursion)
