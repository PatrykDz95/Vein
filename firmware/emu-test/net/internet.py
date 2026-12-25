"""emuinternet on the emulated ESP32, whose Ethernet card reaches the internet through this computer."""
import argparse, os, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import esp32
p = argparse.ArgumentParser(); p.add_argument("--qemu"); p.add_argument("--flash"); p.add_argument("--wasm")
a = p.parse_args(); a.verbose = True; a.machine = "esp32"; a.psram = 0; a.extra = ["-nic", "user,model=open_eth"]
b = esp32.Board(a, tempfile.mkdtemp())
b.until(rb"Hello from Blood!", 30)
b.send(b"VEIW\x03emu\x04pass"); b.until(rb"Hello from Blood!", 40)
with open(a.wasm + "/emuinternet.wasm", "rb") as f: b.upload(f.read())
b.until(rb"internet: done", 150); b.drain(3); b.close()
