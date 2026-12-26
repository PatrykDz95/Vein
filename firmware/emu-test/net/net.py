#!/usr/bin/env python3
"""Runs vein-runner on an emulated ESP32 with a network, against real servers on this computer.

    net.py --qemu QEMU-SYSTEM-XTENSA --flash MERGED.bin --wasm DIR [--psram MB] [--only NAME] [--verbose]

MERGED.bin comes from build.sh, which puts QEMU's Ethernet card in the place of Wi-Fi: lwIP, the
Arduino core's clients and servers, mbedTLS and vein-runner are the real ones, and so is Mosquitto.
Wi-Fi's own buffers are allocated too, but its radio side is not there, so on a real board a little
less memory is left than here. DIR holds mcublink.wasm, emunet.wasm and emutls.wasm; the MQTT
examples are built here, for this test's brokers. Needs openssl, mosquitto, mosquitto_sub and blood.
"""
import argparse
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..", "..")
sys.path.insert(0, os.path.join(HERE, ".."))
import board as boards  # noqa: E402
import esp32  # noqa: E402  the emulated board

HOST = "10.0.2.2"  # this computer, as the board sees it
UPLOADS = 14242    # the board's port 4242, as this computer sees it
Failed = boards.Failed


def run(*command):
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode != 0:
        raise SystemExit("%s failed:\n%s" % (" ".join(command), done.stdout))
    return done.stdout


# --- certificates ---

def certificates(d):
    """ca.pem and other.pem, and four servers' certificates: good, stranger, misnamed, expired.

    They form the chain Let's Encrypt's do since 2026: an authority and one below it with keys of 4096
    bits, an intermediate that signs and the server with 2048. The server sends all but the first.
    Checking them takes the most memory a program ever needs."""
    for name in ("ca", "other"):
        run("openssl", "req", "-x509", "-newkey", "rsa:4096", "-nodes", "-days", "3650", "-subj", "/CN=Vein test " + name,
            "-keyout", "%s/%s.key" % (d, name), "-out", "%s/%s.pem" % (d, name))
    with open(d + "/ca.cnf", "w") as f:
        f.write("[ca]\ndefault_ca=c\n[c]\ndatabase=%s/index.txt\nnew_certs_dir=%s\nrand_serial=yes\n"
                "default_md=sha256\nunique_subject=no\npolicy=p\n[p]\ncommonName=supplied\n" % (d, d))
    open(d + "/index.txt", "w").close()
    now = time.time()
    for name, signer, host, start, end in (("root", "ca", "Vein test root", -1, 365), ("middle", "root", "Vein test middle", -1, 365), ("good", "middle", HOST, -1, 365),
                                           ("stranger", "other", HOST, -1, 365), ("misnamed", "middle", "example.com", -1, 365),
                                           ("expired", "middle", HOST, -30, -1)):
        at = "%s/%s" % (d, name)
        run("openssl", "req", "-newkey", "rsa:4096" if name == "root" else "rsa:2048", "-nodes", "-subj", "/CN=" + host, "-keyout", at + ".key", "-out", at + ".csr")
        with open(at + ".ext", "w") as f:
            if name in ("root", "middle"):
                f.write("basicConstraints=critical,CA:TRUE\nkeyUsage=keyCertSign\n")
            else:
                f.write("subjectAltName=%s:%s\n" % ("IP" if host == HOST else "DNS", host))
        day = lambda n: time.strftime("%Y%m%d%H%M%SZ", time.gmtime(now + n * 86400))
        run("openssl", "ca", "-batch", "-notext", "-config", d + "/ca.cnf", "-cert", "%s/%s.pem" % (d, signer),
            "-keyfile", "%s/%s.key" % (d, signer), "-in", at + ".csr", "-out", at + ".pem",
            "-startdate", day(start), "-enddate", day(end), "-extfile", at + ".ext")
        if signer in ("root", "middle"):
            with open(at + ".pem", "a") as chain, open("%s/%s.pem" % (d, signer)) as above:
                chain.write(above.read())


# --- servers; the ports are those in main.blood here and in ../tls ---

def serve(port, handle, cert=None):
    listener = socket.create_server(("127.0.0.1", port))
    context = None
    if cert:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert + ".pem", cert + ".key")

    def one(c):
        try:
            if context:
                c = context.wrap_socket(c, server_side=True)
            handle(c)
        except OSError:  # ssl.SSLError is one: the board refused the certificate, as it should
            pass
        finally:
            c.close()

    def loop():
        while True:
            threading.Thread(target=one, args=(listener.accept()[0],), daemon=True).start()

    threading.Thread(target=loop, daemon=True).start()


def http(c, more=0, hold=0):
    """GET /N answers with N bytes, and says there are `more` than that."""
    got = b""
    while b"\r\n\r\n" not in got:
        part = c.recv(1000)
        if not part:
            return
        got += part
    n = int(got.split()[1][1:])
    c.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: %d\r\n\r\n" % (n + more) + b"x" * n)
    time.sleep(hold)


def servers(d):
    with open(d + "/ca.pem", "rb") as f:
        ca = f.read()
    serve(18800, lambda c: c.sendall(ca))
    serve(18802, lambda c: time.sleep(5))
    serve(18803, http)
    serve(18804, lambda c: http(c, hold=30))
    serve(18805, lambda c: http(c, more=500))
    for port, cert in ((18840, "good"), (18841, "stranger"), (18842, "misnamed"), (18843, "expired")):
        serve(port, http, "%s/%s" % (d, cert))


def broker(d):
    run("mosquitto_passwd", "-c", "-b", d + "/passwd", "vein", "secret")
    with open(d + "/mosquitto.conf", "w") as f:
        f.write("per_listener_settings true\nlistener 18830 127.0.0.1\nallow_anonymous true\n"
                "listener 18831 127.0.0.1\npassword_file %s/passwd\ncertfile %s/good.pem\nkeyfile %s/good.key\n" % (d, d, d))
        if os.getuid() == 0:
            f.write("user root\n")
    return start_broker(d)


def start_broker(d):
    log = open(d + "/mosquitto.log", "a")
    p = subprocess.Popen(["mosquitto", "-c", d + "/mosquitto.conf"], stdout=log, stderr=subprocess.STDOUT)
    for _ in range(50):
        try:
            socket.create_connection(("127.0.0.1", 18831), 1).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise SystemExit("mosquitto did not start; see %s/mosquitto.log" % d)


def heard(topic, count, seconds):
    """The next `count` messages on `topic` as (topic, text) pairs, retained ones first."""
    out = subprocess.run(["mosquitto_sub", "-h", "127.0.0.1", "-p", "18830", "-t", topic, "-v", "-C", str(count), "-W", str(seconds)],
                         stdout=subprocess.PIPE, text=True).stdout
    return [tuple(line.split(" ", 1)) for line in out.splitlines()]


# --- the MQTT examples, as someone would set them up ---

def examples(d):
    w = d + "/workspace"
    os.mkdir(w)
    for name in ("vein", "examples", "tools"):
        shutil.copytree(os.path.join(ROOT, name), os.path.join(w, name))
    shutil.copytree(os.path.join(HERE, "..", "tls"), w + "/tls")
    with open(w + "/workspace.blood", "w") as f:
        f.write('Workspace {\n    members: ["vein", "examples/*", "tls"]\n    toolchain: "0.0.22"\n}\n')
    with open(d + "/ca.pem") as f:
        ca = f.read().replace("\n", "\\n")

    def change(path, *changes):
        with open(path) as f:
            text = f.read()
        for old, new in changes:
            text, n = re.subn(old, lambda m: new, text, count=1)
            if n != 1:
                raise SystemExit("%s has no %s" % (path, old))
        with open(path, "w") as f:
            f.write(text)

    address = (r'BROKER: str = "[^"]*"', 'BROKER: str = "%s"' % HOST)
    change(w + "/examples/mcunet/main.blood", address, (r"PORT: u16 = \d+", "PORT: u16 = 18830"))
    change(w + "/examples/mcucloud/main.blood", address, (r"PORT: u16 = \d+", "PORT: u16 = 18831"),
           (r'USER: str = "[^"]*"', 'USER: str = "vein"'), (r'PASSWORD: str = "[^"]*"', 'PASSWORD: str = "secret"'),
           (r"login, vein\.ISRG_ROOT_X1", 'login, "%s"' % ca))
    # emutls without its large messages, for a board short of RAM.
    change(w + "/tls/main.blood", (r"(?s)    let login: vein\.MqttLogin.*?(?=    for c in \[)", ""))
    for name, out in (("mcunet", "mcunet"), ("mcucloud", "mcucloud"), ("emutls", "emurefuse")):
        subprocess.run([w + "/tools/build-mcu.sh", name + ".vein_main", "%s/%s.wasm" % (d, out)], cwd=w, check=True,
                       stdout=subprocess.DEVNULL)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--qemu", required=True)
    p.add_argument("--flash", required=True)
    p.add_argument("--wasm", required=True)
    p.add_argument("--psram", type=int, default=0)
    p.add_argument("--only")
    p.add_argument("--verbose", action="store_true")
    args = p.parse_args()
    args.machine = "esp32"
    args.extra = ["-nic", "user,model=open_eth,hostfwd=tcp:127.0.0.1:%d-:4242" % UPLOADS]
    d = tempfile.mkdtemp(prefix="vein-net-")

    certificates(d)
    servers(d)
    mosquitto = broker(d)
    examples(d)
    board = esp32.Board(args, d)
    def wasm(name):
        path = os.path.join(d, name + ".wasm")
        with open(path if os.path.exists(path) else os.path.join(args.wasm, name + ".wasm"), "rb") as f:
            return f.read()

    def stress(*what):
        out = os.path.join(d, "stress.wasm")
        run(sys.executable, esp32.STRESS, *what, out)
        with open(out, "rb") as f:
            return f.read()

    checks = boards.Checks(board, wasm, stress, args.only)
    check, expect = checks.check, checks.expect

    def stop():
        """Stops the program with an upload; what it used."""
        board.drain(2.5)
        mark = len(board.log)
        report = checks.blink()
        # Of what emu_wifi.cpp saw, every millisecond, since the program started.
        since = board.log[:mark].rfind(b"vein: starting the program")
        lowest = min((int(n) for n in re.findall(rb"emu: lowest free memory in 2 s: (\d+)", board.log[since:mark])), default=None)
        return "C stack %s of %s KB, lowest free memory %s KB%s" % (
            boards.number(r"C stack: (\d+) KB", report), boards.number(r"used of (\d+) KB", report),
            boards.number(r"lowest free memory while it ran: (\d+) KB", report),
            ", %d in between" % (lowest // 1024) if lowest is not None else "")

    def joins():
        checks.boot()
        board.send(b"VEIW\x03emu\x04pass")
        line = expect(rb"wifi: connected, [^\n]*uploads on port 4242", 30).strip().splitlines()[-1]
        expect(rb"Hello from Blood!", 15)
        return line

    checks.only = None  # everything else needs it
    check("takes Wi-Fi settings and connects", joins)
    checks.only = args.only

    def weather():
        board.upload(wasm("mcuweather"))
        expect(rb"weather: BME280 and display found", 30)
        board.drain(5)
        return stop()

    check("mcuweather: sensor and display", weather)

    def mqtt():
        """mcunet: Home Assistant finds the sensors, readings come, and the broker says when it goes."""
        board.upload(wasm("mcunet"))
        expect(rb"mqtt: connected to [^\n]*announced to Home Assistant", 40)
        configs = heard("homeassistant/#", 3, 20)
        names = sorted(json.loads(text)["name"] for _, text in configs)
        if names != ["Humidity", "Pressure", "Temperature"]:
            raise Failed("Home Assistant would see %s" % configs)
        config = json.loads(configs[0][1])
        if config["availability_topic"] != "vein/weather/status" or config["device"]["identifiers"] != ["vein_weather"]:
            raise Failed("the config is %s" % config)
        got = heard("vein/weather", 1, 30)
        if not got or json.loads(got[0][1]) != {"temperature": 25.08, "pressure": 1006.53, "humidity": 54.9}:
            raise Failed("the reading was %s" % got)
        if heard("vein/weather/status", 1, 10) != [("vein/weather/status", "online")]:
            raise Failed("the board is not online")
        used = stop()
        if heard("vein/weather/status", 1, 10) != [("vein/weather/status", "offline")]:
            raise Failed("the broker did not say the board has gone")
        return used

    check("mcunet: MQTT and Home Assistant", mqtt)

    def cloud():
        board.upload(wasm("mcucloud"))
        expect(rb"mqtt: connected to [^\n]*over TLS", 60)
        got = heard("vein/garden", 1, 40)
        if not got or json.loads(got[0][1])["temperature"] != 25.08:
            raise Failed("the reading was %s" % got)
        return stop()

    check("mcucloud: MQTT over TLS, with a password", cloud)

    def broker_dies():
        nonlocal mosquitto
        board.upload(wasm("mcunet"))
        expect(rb"mqtt: \{", 60)
        mosquitto.kill()
        mosquitto.wait()
        said = expect(rb"mqtt: Error\.[^\n]*\n", 40).strip().splitlines()[-1]
        expect(rb"vein_main returned 1", 10)
        mosquitto = start_broker(d)
        return said

    check("the broker goes away", broker_dies)

    check("120 blocks inside one another, network on", checks.nested)

    def over_the_network():
        """The real uploader, over TCP, while a program runs; the log comes back over it."""
        out = run("blood", "run", "upload.main", "--", "tcp:127.0.0.1:%d" % UPLOADS, os.path.join(args.wasm, "mcublink.wasm"), "--watch", "4")
        if "the board runs the new program" not in out or "Hello from Blood!" not in out:
            raise Failed("the uploader said: " + out)
        expect(rb"Hello from Blood!", 15)

    os.chdir(ROOT)
    check("an upload over the network", over_the_network)

    def big():
        """A program that does not fit the free RAM in one piece: mcublink and 120 KB of nothing."""
        extra = b"\x07padding" + b"\xA5" * 120000
        size, leb = len(extra), b""
        while size:
            leb += bytes([size & 0x7F | (0x80 if size > 0x7F else 0)])
            size >>= 7
        program = wasm("mcublink") + b"\x00" + leb + extra
        board.upload(program)
        expect(rb"Hello from Blood!", 15)
        # Not whether it runs: QEMU's boot ROM can reset the board once more by its watchdog, which the
        # runner takes for a crash of the program.
        board.reset()
        expect(rb"loaded the saved program", 45)
        # And one that breaks off halfway leaves a board that takes the next one.
        board.send(b"VEIN\x01" + len(program).to_bytes(4, "little") + bytes(4))
        expect(rb"READY\r?\n", 5)
        board.send(program[:5000])
        expect(rb"upload failed: upload timed out", 10)
        expect(rb"Hello from Blood!", 15)
        return "%d KB" % (len(program) // 1024)

    check("a program bigger than the free RAM", big)

    def says(name, *lines):
        def body():
            board.upload(wasm(name))
            out = expect(rb"(net|tls): done", 150) + board.drain(0.5)
            for line in lines:
                if not re.search(line, out):
                    raise Failed("%s did not say %r" % (name, line))
            return "lowest free memory %s KB" % boards.number(r"lowest free memory while it ran: (\d+) KB", out)
        return body

    check("TCP, HTTP and MQTT, right and wrong", says(
        "emunet", r"unknown host: Error\.UnknownHost", r"closed port: Error\.Io \{ code: 111 \}", r"mute server: 0 bytes after 7\d\d ms",
        r"http: 200, 2000 bytes", r"http kept open: 200, 2000 bytes in \d{1,3} ms", r"http cut short: Error\.Disconnected",
        r"emunet/plain: 3000 bytes back", r"mqtt: ok"))
    refused = r"Error\.Io \{ code: 71 \}"
    wrong_ones = (
        "tls stranger: " + refused, "tls misnamed: " + refused, "tls expired: " + refused, "tls not TLS: " + refused,
        "tls closed: " + refused, r"tls no certificate: Error\.Io \{ code: 22 \}", r"tls bad certificate: Error\.Io \{ code: 22 \}",
        r"tls five times: 5")
    if args.psram:
        check("TLS, right and wrong", says(
            "emutls", r"emunet/tls: 3000 bytes back", r"mqtts: ok", r"https: 200, 9000 bytes", *wrong_ones))
    else:
        check("TLS, right and wrong certificates", says("emurefuse", *wrong_ones))

    def leaks():
        """What connections leave behind must not add up, nor lie about in the middle of the free memory."""
        free = []
        for i in range(4):
            board.upload(wasm("mcucloud" if i % 2 else "mcunet"))
            expect(rb"mqtt: \{", 60)
            board.upload(wasm("mcublink"))
            line = expect(rb"starting the program: [^\n]*\n", 15)
            free.append(boards.number(r"program: (\d+) KB free", line))
            largest = boards.number(r"largest block (\d+) KB", line)
            if largest < 100:
                raise Failed("the free memory is in pieces, the largest %d KB" % largest)
            board.drain(1.0)
        if free[0] - free[-1] > 6:
            raise Failed("free memory shrinks: %s KB" % free)
        return "free memory after each: %s KB, the largest block %d" % (free, largest)

    check("four connections in a row, no leak", leaks)

    def browser():
        """Wi-Fi set up from a browser: Improv, as the installer page's ESP Web Tools speak it."""
        def packet(kind, data):
            head = b"IMPROV\x01" + bytes([kind, len(data)]) + data
            return head + bytes([sum(head) & 0xFF])

        def ask(command, *strings, spoil=0):
            data = b"".join(bytes([len(s)]) + s for s in strings)
            whole = packet(3, bytes([command, len(data)]) + data)
            board.send(whole[:-1] + bytes([(whole[-1] + spoil) & 0xFF]))
            return len(board.log)

        def answers(since, done, seconds=10):
            """The packets that came: (type, bytes), or for a result its strings. Up to the one `done` likes."""
            end, at, got = time.time() + seconds, since, []
            while time.time() < end:
                board.pump(0.05)
                while True:
                    at = board.log.find(b"\nIMPROV\x01", since)
                    if at < 0 or len(board.log) < at + 11 or len(board.log) < at + 12 + board.log[at + 9]:
                        break
                    kind, data = board.log[at + 8], board.log[at + 10:at + 10 + board.log[at + 9]]
                    if packet(kind, data) != board.log[at + 1:at + 11 + len(data)]:
                        raise Failed("a damaged packet: %r" % board.log[at:at + 12 + len(data)])
                    since = at + 11 + len(data)
                    if kind == 4:
                        strings, i = [], 2
                        while i < len(data):
                            strings.append(data[i + 1:i + 1 + data[i]].decode())
                            i += 1 + data[i]
                        data = (data[0], strings)
                    got.append((kind, data))
                    if done(got[-1]):
                        return got
            raise Failed("the board answered only %r" % got)

        def same(got, want):
            if got != want:
                raise Failed("the board answered %r, not %r" % (got, want))

        start = len(board.log)
        same(answers(ask(2), lambda p: p[0] == 4), [(1, b"\x04"), (4, (2, []))])
        about = answers(ask(3), lambda p: p[0] == 4)[0][1][1]
        if about[0] != "vein-runner" or about[2:] != ["ESP32", "vein-123456"]:
            raise Failed("it says it is %s" % about)
        same(answers(ask(9), lambda p: p[0] == 2), [(2, b"\x02")])
        same(answers(ask(2, spoil=1), lambda p: p[0] == 2), [(2, b"\x01")])
        if b"stopped for an upload" in board.log[start:]:
            raise Failed("a question stopped the program")
        same(answers(ask(4), lambda p: p == (4, (4, []))),
             [(4, (4, ["VEIN home", "-40", "YES"])), (4, (4, ["caf\u00e9", "-60", "NO"])), (4, (4, []))])
        expect(rb"Hello from Blood!", 15)
        same(answers(ask(1, b"slow", b"pass"), lambda p: p == (1, b"\x02"), 30), [(1, b"\x03"), (2, b"\x03"), (1, b"\x02")])
        expect(rb"wifi: connected, [^\n]*uploads on port 4242", 30)  # back on the network it was on
        same(answers(ask(1, b"VEIN home", b"pass word"), lambda p: p[0] == 4, 30), [(1, b"\x03"), (1, b"\x04"), (4, (1, []))])
        expect(rb"Hello from Blood!", 15)
        return "%s %s" % (about[0], about[1])

    check("Wi-Fi set up from a browser", browser)

    def slow():
        """Wi-Fi that is up only after the program has started: the runner sees to the rest by itself."""
        board.send(b"VEIW\x04slow\x04pass")
        expect(rb"emu: the heap is whole", 10)
        start = time.time()
        board.upload(wasm("mcublink"))  # which does not have to wait for it
        if time.time() - start > 8:
            raise Failed("an upload had to wait for the network")
        expect(rb"Hello from Blood!", 15)
        expect(rb"wifi: connected, [^\n]*uploads on port 4242", 30)
        over_the_network()

    check("a network that comes up late", slow)

    board.close()
    mosquitto.kill()
    if checks.failures:
        print("%d check(s) failed; the servers' files are in %s" % (checks.failures, d))
        return 1
    shutil.rmtree(d, ignore_errors=True)
    print("the network on an emulated ESP32%s: all checks passed" % (" with PSRAM" if args.psram else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
