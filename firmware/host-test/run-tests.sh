#!/bin/sh
# Runs real Blood programs through vein-runner's portable core on a simulated board:
# builds the board examples to WebAssembly, builds vein-sim, checks what each program does,
# uploads over a pseudo-terminal and over TCP with tools/upload, publishes to a fake MQTT
# broker, and compile-checks the firmware.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
expect() { grep -qF -- "$2" "$1" || { cat "$1" >&2; fail "expected '$2' in $(basename "$1")"; }; }

for p in mcublink mculamp mcuweather mcuparking mcunet mcutoggle mcucloud mcuknob mcubench mcuclock emudevices; do
    "$root/tools/build-mcu.sh" "$p.vein_main" "$out/$p.wasm" > /dev/null
done
# wasm3 compiles what a program calls, so its size shows up several times over in RAM. The MQTT
# example was 109 KB until its JSON stopped going through std's UTF-8 validator; keep it lean.
size=$(wc -c < "$out/mcunet.wasm")
[ "$size" -lt 65536 ] || fail "the MQTT example is $size bytes of WebAssembly; it was 49 KB"
# Programs that use pins were 70 KB while vein.Board kept its pin modes in a Mutex, whose wait
# path pulls in std's thread pool (tools/wasm-size.py shows what a program is made of).
for p in mcublink mculamp mcuparking mcutoggle mcuknob mcuclock; do
    size=$(wc -c < "$out/$p.wasm")
    [ "$size" -lt 32768 ] || fail "$p is $size bytes of WebAssembly; they were 19-28 KB (a Mutex on the board path?)"
done
# The runner's built-in program is the blink as the library builds it now.
built=$(sed -n 's/^static const uint32_t vein_default_app_len = \([0-9]*\)u;$/\1/p' "$here/../vein-runner/src/default_app.h")
[ "$built" = "$(wc -c < "$out/mcublink.wasm" | tr -d ' ')" ] || fail "firmware/vein-runner/src/default_app.h is not the current blink: rebuild it with tools/wasm2h.py"

"$here/build.sh" "$out/vein-sim" > /dev/null

"$out/vein-sim" --stop-after 4000 "$out/mcublink.wasm" > "$out/blink.txt"
expect "$out/blink.txt" "log: Hello from Blood! Blinking the LED on pin 2."
expect "$out/blink.txt" "[    2.000s] GPIO 2 -> 1"

# The knob: one click clockwise turns the servo from 90 to 95 degrees; a click on the knob eases it
# back to 90 over half a second, once the double-click window has passed.
"$out/vein-sim" --at 1000:18=0 --at 1002:19=0 --at 1004:18=1 --at 1006:19=1 --at 1500:21=0 --at 1600:21=1 \
    --stop-after 3000 "$out/mcuknob.wasm" > "$out/knob.txt"
expect "$out/knob.txt" "[    1.010s] PWM 13: 50 Hz, duty 5095/65535"
expect "$out/knob.txt" "[    2.500s] PWM 13: 50 Hz, duty 4915/65535"
# It counts the knob with the board's hardware counter, through the firmware's imports: a click
# whose four changes all land within one millisecond, too fast for polling to see any of them,
# still turns the servo.
expect "$out/knob.txt" "encoder counter 0 on GPIO 18 and 19"

# The desk clock: a DS3231 and a 16x2 LCD on a PCF8574 backpack, both on the sim's I2C bus; the
# time is redrawn as the clock's second moves on.
"$out/vein-sim" --ds3231 --lcd --stop-after 2500 "$out/mcuclock.wasm" > "$out/clock.txt"
expect "$out/clock.txt" "LCD row 0: \"2026-12-25   Fri\""
expect "$out/clock.txt" "LCD row 1: \"03:50:19  21.50C\""
expect "$out/clock.txt" "LCD row 1: \"03:50:21  21.50C\""
"$out/vein-sim" --at 1000:18=0 --at 1000:19=0 --at 1000:18=1 --at 1000:19=1 --stop-after 1500 \
    "$out/mcuknob.wasm" > "$out/knob-fast.txt"
expect "$out/knob-fast.txt" "[    1.000s] PWM 13: 50 Hz, duty 5095/65535"

# The benchmark runs to the end (the sim's clock only moves with sleeps, so its figures are 0).
"$out/vein-sim" --stop-after 60000 "$out/mcubench.wasm" > "$out/bench.txt"
expect "$out/bench.txt" "log: bench: summary loop="
expect "$out/bench.txt" "result: vein_main returned 0"

# The tutorial's program: the pull-up holds the button high until the scripted click.
"$out/vein-sim" --at 1000:4=0 --at 1100:4=1 --at 2000:4=0 --at 2100:4=1 --stop-after 3000 "$out/mcutoggle.wasm" > "$out/toggle.txt"
expect "$out/toggle.txt" "[    1.500s] GPIO 2 -> 1"
expect "$out/toggle.txt" "[    2.500s] GPIO 2 -> 0"

"$out/vein-sim" --at 1500:17=1 --at 1600:17=0 --at 45000:17=1 --stop-after 80000 "$out/mculamp.wasm" > "$out/lamp.txt"
expect "$out/lamp.txt" "[    1.500s] GPIO 18 -> 1"
expect "$out/lamp.txt" "[   31.500s] GPIO 18 -> 0"
expect "$out/lamp.txt" "[   75.000s] GPIO 18 -> 0"

"$out/vein-sim" --bme280 --ssd1306 --stop-after 5000 "$out/mcuweather.wasm" > "$out/weather.txt"
expect "$out/weather.txt" "log: weather: BME280 and display found"
expect "$out/weather.txt" "log: 25.08 °C, 1006.53 hPa, 54.9 %"
expect "$out/weather.txt" "display: 4096 bytes sent"
stack=$(sed -n 's/^C stack used: \([0-9]*\) bytes$/\1/p' "$out/weather.txt")
[ "$stack" -lt 32768 ] || fail "the weather program needs $stack bytes of C stack; the ESP32 runner gives 48 KiB"

# The program that emu-test runs against timed devices, here with the sim's own.
"$out/vein-sim" --dht --ds18b20 15=2500 --pulse 3=1166 --stop-after 1000 "$out/emudevices.wasm" > "$out/devices.txt"
expect "$out/devices.txt" "log: dht22: 225 553"
expect "$out/devices.txt" "log: ds18b20: 2500"
expect "$out/devices.txt" "log: distance: 199 mm"
expect "$out/devices.txt" "log: i2c write 300: Error.Io { code: 90 }"

"$out/vein-sim" --bme280 --stop-after 1000 "$out/mcuweather.wasm" > "$out/nodisplay.txt"
expect "$out/nodisplay.txt" "log: weather: BME280 found, no display"

"$out/vein-sim" --stop-after 1000 "$out/mcuweather.wasm" > "$out/nosensor.txt" || true
expect "$out/nosensor.txt" "log: weather: no BME280 at 0x76 or 0x77"

# wasm3 cannot tail-call on Xtensa (ESP32, ESP32-S3) or Cortex-M0+ (RP2040). There vein-runner's
# wasm3 hands each next operation back to a dispatch loop (a trampoline), so the C stack grows
# with calls and loops, not with the code run.
# A 32-bit sim built that way checks it and estimates what programs need there (x86 passes
# arguments on the stack, so it errs on the high side), and must behave exactly as a 32-bit sim
# with guaranteed tail calls does. Those need musttail: clang, or GCC 15 and later (the ESP32 and
# Pico cores ship GCC 15 and 16; an older GCC would quietly build the trampoline into it too).
CC="${CC:-cc} -m32" "$here/build.sh" "$out/vein-sim-notail" -DM3_HAS_TAIL_CALL=0 -fno-optimize-sibling-calls \
    -Dd_m3NativeStackMargin=16384 > /dev/null
CC="${TAIL_CC:-clang} -m32" "$here/build.sh" "$out/vein-sim-tail" > /dev/null \
    || fail "no compiler with musttail for the reference sim (set TAIL_CC, e.g. to clang)"
if nm "$out/vein-sim-tail" | grep -q " m3_bounce$"; then fail "the reference sim uses the trampoline: its compiler lacks musttail"; fi
for p in mcublink mculamp mcuparking mcuweather mcutoggle mcuknob mcuclock; do
    set -- --bme280 --ssd1306 --ds3231 --lcd --pulse 5=1166 --at 1500:17=1 --at 1000:4=0 --at 1100:4=1 --stop-after 3000 "$out/$p.wasm"
    "$out/vein-sim-notail" "$@" > "$out/notail-$p.txt" 2>&1 || true
    "$out/vein-sim-tail" "$@" > "$out/tail-$p.txt" 2>&1 || true
    grep -v "^C stack used\|^heap peak" "$out/tail-$p.txt" > "$out/tail-$p.cmp"
    grep -v "^C stack used\|^heap peak" "$out/notail-$p.txt" > "$out/notail-$p.cmp"
    cmp -s "$out/tail-$p.cmp" "$out/notail-$p.cmp" || { diff "$out/tail-$p.cmp" "$out/notail-$p.cmp" >&2; fail "$p behaves differently without tail calls"; }
    echo "C stack without tail calls, $p: $(sed -n 's/^C stack used: \([0-9]*\) bytes$/\1/p' "$out/notail-$p.txt") bytes"
done
# The MQTT example, against a broker on this machine, on the same sim.
python3 "$here/fake_broker.py" 18885 7 > "$out/notail-broker.txt" 2>&1 &
notail_broker=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^PORT ' "$out/notail-broker.txt" && break; sleep 0.3; done
"$out/vein-sim-notail" --bme280 --connect-to 127.0.0.1:18885 --stop-after 25000 "$out/mcunet.wasm" > "$out/notail-mcunet.txt" 2>&1 || true
wait "$notail_broker" || true
expect "$out/notail-mcunet.txt" "log: mqtt: connected"
echo "C stack without tail calls, mcunet: $(sed -n 's/^C stack used: \([0-9]*\) bytes$/\1/p' "$out/notail-mcunet.txt") bytes"
# Every example fits the C stack of a plain ESP32: 40 KB, or 28 with Wi-Fi on, less a margin of 12.
# It took 133 KB before the trampoline. An x86 needs half as much again: the 18 KB of mcunet here are
# 12 on an emulated ESP32 (firmware/emu-test).
for p in mcublink mculamp mcuparking mcuweather mcutoggle mcuknob mcuclock mcunet; do
    stack=$(sed -n 's/^C stack used: \([0-9]*\) bytes$/\1/p' "$out/notail-$p.txt")
    [ "$stack" -lt 24576 ] || fail "$p needs $stack bytes of C stack without tail calls; too much for a plain ESP32"
done
# With Wi-Fi on, a plain ESP32 has about 155 KB left, and 50 of instruction RAM for compiled code. The
# MQTT example is what has to fit; its heap here is the program's 64 KB, the file itself, and wasm3's.
heap=$(sed -n 's/^heap peak: \([0-9]*\) bytes.*$/\1/p' "$out/notail-mcunet.txt")
wasm3=$((heap - 65536 - $(wc -c < "$out/mcunet.wasm")))
echo "wasm3's memory for mcunet: $wasm3 bytes"
[ "$wasm3" -lt 105000 ] || fail "wasm3 takes $wasm3 bytes for mcunet; a plain ESP32 with Wi-Fi has no room for that"

# There the compiled code is in RAM that takes only whole, aligned words. gcc's address sanitizer
# reports every access wasm3 makes, and word_access.c checks those to its code pages.
mkdir -p "$out/words"
for f in "$here"/../vein-runner/src/wasm3/*.c; do
    gcc -m32 -O1 -std=gnu11 -w -DVEIN_SIM -Dd_m3HasPosixHost=0 -DM3_HAS_TAIL_CALL=0 -DVEIN_CHECK_WORD_ACCESS \
        -I"$here/../vein-runner/src" -fsanitize=kernel-address --param asan-instrumentation-with-call-threshold=0 \
        --param asan-globals=0 --param asan-stack=0 -c "$f" -o "$out/words/$(basename "$f" .c).o"
done
gcc -m32 -O1 -std=gnu11 -w -DVEIN_SIM -I"$here/../vein-runner/src" -I"$here" "$here/main.c" "$here/sim_board.c" \
    "$here/word_access.c" "$here/../vein-runner/src/vein_host.c" "$here/../vein-runner/src/vein_proto.c" \
    "$out"/words/*.o -lm -lpthread -o "$out/vein-sim-words"
for p in mcublink mcuweather mcuparking mcuknob mcuclock emudevices; do
    "$out/vein-sim-words" --bme280 --ssd1306 --ds3231 --lcd --pulse 5=1166 --stop-after 3000 "$out/$p.wasm" > "$out/words-$p.txt" 2>&1 || true
    grep -q "code pages: [1-9][0-9]*, word accesses [1-9][0-9]*, others 0$" "$out/words-$p.txt" \
        || { grep "code page" "$out/words-$p.txt" >&2; fail "$p: wasm3 reads or writes compiled code in pieces of words"; }
done

# A program that parses but cannot be loaded (on a board: usually too little memory) is refused
# with the reason. The runner used to free it twice, which crashed the board instead.
python3 "$here/stress_wasm.py" badload "$out/badload.wasm"
"$out/vein-sim" --stop-after 1000 "$out/badload.wasm" > "$out/badload.txt" 2>&1 || true
expect "$out/badload.txt" "result: load: "

# Compact code numbers the operations a program uses, in a table with room for more than any example
# has. A program that needs more is refused with the reason.
"$here/build.sh" "$out/vein-sim-fewops" -Dd_m3MaxOpTable=120 > /dev/null
"$out/vein-sim-fewops" --stop-after 1000 "$out/mcublink.wasm" > "$out/fewops.txt" 2>&1 || true
expect "$out/fewops.txt" "the program uses too many kinds of operations"
# Wherever the table runs full, the program ends right or with that reason, never wrong.
refused=0
for what in "select 5" "copy 15"; do
    for n in $(seq 1 150); do
        python3 "$here/stress_wasm.py" kinds "$n" "${what% *}" "$out/kinds.wasm"
        "$out/vein-sim-fewops" "$out/kinds.wasm" > "$out/kinds.txt" 2>&1 || true
        if grep -q "the program uses too many kinds of operations" "$out/kinds.txt"; then refused=$((refused + 1))
        else grep -q "result: vein_main returned ${what#* }$" "$out/kinds.txt" || { tail -5 "$out/kinds.txt" >&2; fail "a ${what% *} after $n kinds of operations goes wrong"; }
        fi
    done
done
{ [ $refused -gt 50 ] && [ $refused -lt 250 ]; } || fail "the table of operations ran full $refused times in 300"

# Compiling recurses once per nested block, and vein_main is compiled before the checks that running
# code makes: too deep for the stack is refused with the reason, not a crash.
python3 "$here/stress_wasm.py" nested 120 "$out/nested.wasm"
"$out/vein-sim-notail" --c-stack 65536 "$out/nested.wasm" > "$out/nested.txt" 2>&1 || true
expect "$out/nested.txt" "result: vein_main returned 7"
"$out/vein-sim-notail" --c-stack 16384 "$out/nested.wasm" > "$out/nested.txt" 2>&1 || true
expect "$out/nested.txt" "result: out of C stack: vein_main nests its blocks too deep"

# A board short of RAM gives a program part of its 64 KB page. The examples need 13 KB of it at
# most, so they behave the same with 16 KB; a program that goes past what there is says so, and
# is refused more pages rather than given ones that are not there.
for p in mcublink mculamp mcuparking mcuweather mcutoggle mcuknob mcuclock; do
    set -- --bme280 --ssd1306 --ds3231 --lcd --pulse 5=1166 --at 1500:17=1 --at 1000:4=0 --at 1100:4=1 --stop-after 3000 "$out/$p.wasm"
    "$out/vein-sim" "$@" 2>&1 | grep -v "^heap peak" > "$out/page-$p.cmp" || true
    "$out/vein-sim" --memory 16384 "$@" 2>&1 | grep -v "^heap peak" > "$out/short-$p.cmp" || true
    cmp -s "$out/page-$p.cmp" "$out/short-$p.cmp" || { diff "$out/page-$p.cmp" "$out/short-$p.cmp" >&2; fail "$p behaves differently with 16 KB of memory"; }
    static=$(sed -n 's/^static memory: \([0-9]*\) bytes$/\1/p' "$out/page-$p.cmp")
    { [ "$static" -gt 8192 ] && [ "$static" -lt 12288 ]; } || fail "$p: $static bytes of stack and constants, or misread"
done
python3 "$here/stress_wasm.py" touch 30000 "$out/touch.wasm"
"$out/vein-sim" --memory 24576 "$out/touch.wasm" > "$out/touch.txt" 2>&1 || true
expect "$out/touch.txt" "result: out of memory: the program went past the 24 KB this board could give it"
"$out/vein-sim" --memory 32768 "$out/touch.wasm" > "$out/touch.txt" 2>&1 || true
expect "$out/touch.txt" "result: vein_main returned 0"
"$out/vein-sim" "$out/touch.wasm" > "$out/touch.txt" 2>&1 || true
expect "$out/touch.txt" "result: vein_main returned 1"

# So is one whose vein_main wasm3 cannot compile. The runner used to say it was not exported.
python3 "$here/stress_wasm.py" locals 600 "$out/locals.wasm"
"$out/vein-sim" --stop-after 1000 "$out/locals.wasm" > "$out/locals.txt" 2>&1 || true
expect "$out/locals.txt" "result: vein_main: compiling function overran its stack height limit"

# Programs built to push the C stack end with a result, never a crash. Long code with no call,
# loop or branch costs no stack now; a deep recursion that then compiles a deeply nested function
# still runs out, and must say so. (wasm3 checks at calls and loops and keeps a margin below for
# what runs between checks, the board's own functions included: a quarter of the stack, at most
# 16 KiB. A real program on a stack far too small can still overrun it there.)
python3 "$here/stress_wasm.py" straight 5000 "$out/straight.wasm"
python3 "$here/stress_wasm.py" recurse 250 40 "$out/recurse.wasm"
"$out/vein-sim-notail" --c-stack 49152 --stop-after 3000 "$out/straight.wasm" > "$out/stress-straight.txt" 2>&1 || true
expect "$out/stress-straight.txt" "result: vein_main returned 157276"
"$out/vein-sim-notail" --c-stack 40960 --stop-after 3000 "$out/recurse.wasm" > "$out/stress-recurse.txt" 2>&1 || true
expect "$out/stress-recurse.txt" "result: out of C stack"
for p in straight recurse; do
    "$out/vein-sim" --c-stack 40960 --stop-after 3000 "$out/$p.wasm" > "$out/stress-tail-$p.txt" 2>&1 || true
    grep -q "^result: " "$out/stress-tail-$p.txt" || { cat "$out/stress-tail-$p.txt" >&2; fail "$p crashed the sim"; }
done

# An obstacle 20 cm away: seven of eight LEDs, the last lit ones red.
"$out/vein-sim" --pulse 5=1166 --stop-after 250 "$out/mcuparking.wasm" > "$out/parking.txt"
expect "$out/parking.txt" "log: parking: 19 cm"
expect "$out/parking.txt" "STRIP 13: 8 LEDs 003200 003200 003200 3e2500 3e2500 3e2500 450000 000000"
"$out/vein-sim" --stop-after 250 "$out/mcuparking.wasm" > "$out/parking-clear.txt"
expect "$out/parking-clear.txt" "STRIP 13: 8 LEDs 000000 000000"

# The MQTT weather program against a broker on this machine: it says it is online, announces its
# three sensors to Home Assistant (all retained), then three readings arrive.
python3 "$here/fake_broker.py" 18883 7 > "$out/broker.txt" 2>&1 &
broker=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^PORT ' "$out/broker.txt" && break; sleep 0.3; done
"$out/vein-sim" --bme280 --connect-to 127.0.0.1:18883 --stop-after 40000 "$out/mcunet.wasm" > "$out/mqtt.txt" || true
wait "$broker" || true
expect "$out/mqtt.txt" "log: mqtt: connected to 192.168.1.10, publishing on vein/weather, announced to Home Assistant"
expect "$out/broker.txt" "CONNECT vein-weather will vein/weather/status offline (retained)"
expect "$out/broker.txt" "PUBLISH (retained) vein/weather/status online"
expect "$out/broker.txt" 'PUBLISH (retained) homeassistant/sensor/vein_weather/temperature/config {"name":"Temperature","unique_id":"vein_weather_temperature","state_topic":"vein/weather","value_template":"{{ value_json.temperature }}","device_class":"temperature","unit_of_measurement":"°C"'
expect "$out/broker.txt" "PUBLISH (retained) homeassistant/sensor/vein_weather/humidity/config"
expect "$out/broker.txt" 'PUBLISH vein/weather {"temperature":25.08,"pressure":1006.53,"humidity":54.9}'
expect "$out/broker.txt" "DONE 7"
# The hosted-broker program: TLS (plain TCP in the sim, which says what a board would check the
# server against), a login, then readings.
python3 "$here/fake_broker.py" 18889 3 > "$out/cloud-broker.txt" 2>&1 &
broker=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^PORT ' "$out/cloud-broker.txt" && break; sleep 0.3; done
"$out/vein-sim" --bme280 --connect-to 127.0.0.1:18889 --stop-after 40000 "$out/mcucloud.wasm" > "$out/cloud.txt" || true
wait "$broker" || true
expect "$out/cloud.txt" "tls: your-cluster.s1.eu.hivemq.cloud:8883 with a CA of 1939 bytes"
expect "$out/cloud.txt" "log: mqtt: connected to your-cluster.s1.eu.hivemq.cloud over TLS"
expect "$out/cloud-broker.txt" "CONNECT vein-garden login vein password of 9 bytes"
expect "$out/cloud-broker.txt" 'PUBLISH vein/garden {"temperature":25.08,"pressure":1006.53}'
expect "$out/cloud-broker.txt" "DONE 3"
"$out/vein-sim" --bme280 --offline --stop-after 40000 "$out/mcunet.wasm" > "$out/mqtt-offline.txt" || true
expect "$out/mqtt-offline.txt" "log: mqtt: no Wi-Fi; set it once with: tools/mcu wifi PORT SSID PASSWORD"

# A simulated board on a pseudo-terminal, as vein-runner on USB: prints "PTY <path>".
serve() {
    "$out/vein-sim" --pty "$@" > "$out/pty.txt" 2>&1 &
    sim=$!
    for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^PTY ' "$out/pty.txt" && break; sleep 0.3; done
    pty=$(sed -n 's/^PTY //p' "$out/pty.txt")
    [ -n "$pty" ] || fail "vein-sim did not open a pseudo-terminal"
}

# Upload with the Blood uploader; the board's first log line comes back over the port.
serve --bme280 --uploads 1 --stop-after 3000
(cd "$root" && blood run upload.main -- "$pty" "$out/mcuweather.wasm" --watch 2) > "$out/upload.txt" 2>&1 || { cat "$out/upload.txt" >&2; fail "upload"; }
wait "$sim" || true
expect "$out/upload.txt" "bytes sent, the board runs the new program"
expect "$out/upload.txt" "board: weather: BME280 found, no display"
expect "$out/pty.txt" "log: 25.08 °C, 1006.53 hPa, 54.9 %"

# A byte lost on the way: the board gives up on the chunk, and the uploader sends it all again.
serve --bme280 --uploads 1 --lose-byte 5000 --stop-after 3000
(cd "$root" && blood run upload.main -- "$pty" "$out/mcuweather.wasm" --watch 2) > "$out/upload-lossy.txt" 2>&1 || { cat "$out/upload-lossy.txt" >&2; fail "upload over a bad cable"; }
wait "$sim" || true
expect "$out/upload-lossy.txt" "upload: trying again"
expect "$out/upload-lossy.txt" "bytes sent, the board runs the new program"

# The same for a program too big for the board's free RAM, which is written to flash as it arrives.
serve --bme280 --uploads 1 --lose-byte 5000 --stop-after 3000 --tight
(cd "$root" && blood run upload.main -- "$pty" "$out/mcuweather.wasm" --watch 2) > "$out/upload-tight.txt" 2>&1 || { cat "$out/upload-tight.txt" >&2; fail "upload in pieces"; }
wait "$sim" || true
expect "$out/upload-tight.txt" "upload: trying again"
expect "$out/upload-tight.txt" "bytes sent, the board runs the new program"
expect "$out/pty.txt" "in pieces"

# tools/mcu sim, and tools/mcu watch: saving a source file uploads the program again.
"$root/tools/mcu" sim "$root/examples/mculamp" -- --at 1500:17=1 --stop-after 40000 > "$out/mcusim.txt" 2>&1
expect "$out/mcusim.txt" "[   31.500s] GPIO 18 -> 0"
serve --bme280
"$root/tools/mcu" watch "$root/examples/mcuweather" "$pty" > "$out/watch.txt" 2>&1 &
watcher=$!
for _ in $(seq 1 120); do grep -q received "$out/pty.txt" && break; sleep 1; done
sleep 3
touch "$root/examples/mcuweather/main.blood"
for _ in $(seq 1 120); do [ "$(grep -c received "$out/pty.txt")" -ge 2 ] && break; sleep 1; done
sleep 2
kill "$watcher" 2> /dev/null || true
wait "$watcher" 2> /dev/null || true
kill "$sim" 2> /dev/null || true
[ "$(grep -c received "$out/pty.txt")" -eq 2 ] || { cat "$out/watch.txt" >&2; fail "watch should upload once at start and once after the save"; }

# Wi-Fi settings over USB, then a program: the board keeps waiting while no one has the port.
serve --uploads 1 --stop-after 1000
VEIN_WATCH_SECONDS=2 "$root/tools/mcu" wifi "$pty" "Dom 5G" "tajne-haslo" > "$out/wifi.txt" 2>&1 || { cat "$out/wifi.txt" >&2; fail "wifi"; }
VEIN_WATCH_SECONDS=2 "$root/tools/mcu" run "$root/examples/mcublink" "$pty" > "$out/after-wifi.txt" 2>&1 || true
wait "$sim" || true
expect "$out/wifi.txt" "upload: Wi-Fi settings saved on the board; it is connecting"
expect "$out/wifi.txt" "board: vein: wifi: connected"
expect "$out/pty.txt" "wifi: Dom 5G (11-character password)"
expect "$out/after-wifi.txt" "bytes sent, the board runs the new program"

# Over the network, as vein-runner on Wi-Fi takes uploads on port 4242.
"$out/vein-sim" --tcp 14242 --uploads 1 --stop-after 1000 > "$out/tcp.txt" 2>&1 &
sim=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q '^TCP ' "$out/tcp.txt" && break; sleep 0.3; done
VEIN_WATCH_SECONDS=2 "$root/tools/mcu" run "$root/examples/mcublink" tcp:127.0.0.1:14242 > "$out/tcp-upload.txt" 2>&1 || true
wait "$sim" || true
expect "$out/tcp-upload.txt" "bytes sent, the board runs the new program"
expect "$out/tcp-upload.txt" "board: Hello from Blood!"
expect "$out/tcp.txt" "received $(wc -c < "$root/examples/mcublink/.vein/mcublink.wasm" | tr -d ' ') bytes"

# tools/mcu scan reads boards from avahi-browse; a stand-in prints what avahi would.
mkdir -p "$out/fakebin"
cat > "$out/fakebin/avahi-browse" << 'AVAHI'
#!/bin/sh
echo "+;eth0;IPv4;vein-a1b2c3;_vein._tcp;local"
echo "=;eth0;IPv4;vein-a1b2c3;_vein._tcp;local;vein-a1b2c3.local;192.168.1.57;4242;\"abi=2\""
echo "=;eth0;IPv6;vein-a1b2c3;_vein._tcp;local;vein-a1b2c3.local;fe80::1;4242;"
AVAHI
chmod +x "$out/fakebin/avahi-browse"
PATH="$out/fakebin:$PATH" "$root/tools/mcu" scan 1 > "$out/scan.txt"
expect "$out/scan.txt" "tcp:vein-a1b2c3.local	192.168.1.57 port 4242"
[ "$(wc -l < "$out/scan.txt")" -eq 1 ] || fail "scan should list the board once, by its IPv4 address"

# The firmware's C and C++ against the Arduino API as the ESP32 and Pico cores declare it.
src="$root/firmware/vein-runner/src"
stubs="$here/arduino-stubs"
for board in -DESP32 "-DESP32 -DVEIN_STUB_USB_PORT" -DARDUINO_ARCH_RP2040 "-DARDUINO_ARCH_RP2040 -DARDUINO_RASPBERRY_PI_PICO_W" -DARDUINO_GENERIC; do
    # shellcheck disable=SC2086 # $board may hold two defines
    for f in vein_board_arduino.cpp vein_store.cpp vein_run.cpp; do
        c++ -std=gnu++17 -Wall -Wextra -Werror -Wno-unused-parameter -fsyntax-only -DARDUINO=10819 $board \
            -I"$stubs" -I"$src" "$src/$f"
    done
    # shellcheck disable=SC2086
    (cd "$root/firmware/vein-runner" && c++ -std=gnu++17 -Wall -Wextra -Werror -Wno-unused-parameter -fsyntax-only \
        -DARDUINO=10819 $board -I"$stubs" -x c++ vein-runner.ino)
done
# Wi-Fi setup from a browser: the packets, damaged ones and noise.
gcc -Wall -Wextra -Werror -g -fsanitize=address,undefined -I"$here/../vein-runner/src" "$here/improv_test.c" \
    "$here/../vein-runner/src/vein_improv.c" -o "$out/improv_test"
"$out/improv_test"

if command -v arm-none-eabi-gcc > /dev/null; then
    for f in "$src"/vein_host.c "$src"/vein_proto.c "$src"/vein_improv.c "$src"/wasm3/*.c; do
        arm-none-eabi-gcc -mcpu=cortex-m0plus -mthumb -Os -std=gnu11 -DARDUINO=10819 -Dd_m3HasPosixHost=0 \
            -I"$src" -c "$f" -o "$out/arm.o"
    done
    echo "cross-compiled the core for Cortex-M0+"
fi
echo "board tests passed"
