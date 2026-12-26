#!/bin/sh
# Tests a real Raspberry Pi with Vein, in one go, and writes down how it went.
#
#   sh pi_test.sh            on the Pi, with nothing connected to header pins 16, 18 and 22 (or to the
#                            pin of hardware PWM, if you turned that on)
#
# It checks pins, I2C, SPI and PWM, asks for two jumper wires on the way (you can skip them), and
# leaves pi-report.txt: send that file, whatever it says. About two minutes. It changes no settings
# and installs nothing.
#
#   --unattended   no questions: skips what needs a wire
#   --report FILE  another name for the report
#
# Needs a 64-bit Raspberry Pi OS, version 12 (Bookworm) or newer.
set -u
here=$(cd "$(dirname "$0")" && pwd)
report=pi-report.txt
ask=1
while [ $# -gt 0 ]; do
    case $1 in
        --unattended) ask=0 ;;
        --report) report=$2; shift ;;
        -h | --help) sed -n '2,/^set/s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) echo "pi_test: no option $1; see --help" >&2; exit 2 ;;
    esac
    shift
done
[ -t 0 ] || ask=0
: > "$report" || exit 2
failed=0

say() { printf '%s\n' "$*" | tee -a "$report"; }

# part TITLE ARGUMENTS...: one part of picheck, on the screen and in the report.
part() {
    say ""
    say "--- $1"
    shift
    out=$("$here/picheck" "$@" 2>&1)
    code=$?
    say "$out"
    case $out in *FAIL*) ;; *) [ $code -eq 0 ] || say "FAIL  picheck ended with code $code" ;; esac
    [ $code -eq 0 ] || failed=$((failed + 1))
}

# wants QUESTION: whether the person did what it asks for, with Enter, or skips it, with s.
wants() {
    if [ $ask -eq 0 ]; then
        say "skip  it needs a wire"
        return 1
    fi
    printf '\n%s\nEnter when it is there, s to skip: ' "$1"
    read -r answer || answer=s
    case $answer in [sSnN]*) say "skip  no wire"; return 1 ;; esac
}

version=$(cat "$here/VERSION" 2>/dev/null || echo "from the repository")
say "Vein's Raspberry Pi test, $version"
say "Board: $(tr -d '\0' < /proc/device-tree/model 2>/dev/null || echo "not a Raspberry Pi?")"
say "System: $([ -r /etc/os-release ] && . /etc/os-release; echo "${PRETTY_NAME:-unknown}"), Linux $(uname -r) $(uname -m)"
# Not the user's name: people post these reports.
say "Groups: $(id -Gn 2>/dev/null | tr ' ' '\n' | grep -E '^(root|sudo|gpio|i2c|spi|dialout|video|kmem)$' | tr '\n' ' ')"
if [ ! -e /lib/ld-linux-aarch64.so.1 ]; then
    say "FAIL  this system is 32-bit, and Blood builds for 64-bit ones only. Raspberry Pi Imager has a 64-bit"
    say "      Raspberry Pi OS for a Pi 3, 4, 5 and Zero 2 W."
    exit 1
fi

if [ $ask -eq 1 ]; then
    printf '\nThis drives header pins 16, 18 and 22 (GPIO 23, 24, 25), and the pin of hardware PWM if that is on.\nNothing may be connected to them. Enter to go on, Ctrl+C to stop: '
    read -r answer || exit 1
fi
part "Pins, nothing connected" pins
say ""
say "--- Pins, with a wire"
if wants "Join header pins 16 and 18 with a jumper wire (GPIO 23 and 24; the 8th and 9th pin of the outer row)."; then
    part "Levels and edges over the wire" wire
fi

i2c=/dev/i2c-1
if [ -e $i2c ]; then
    part "I2C on $i2c" i2c $i2c
else
    say ""
    say "skip  I2C is off. To have it checked: sudo raspi-config nonint do_i2c 0, then run this again"
fi

spi=/dev/spidev0.0
if [ -e $spi ]; then
    say ""
    say "--- SPI on $spi"
    if wants "Join header pins 19 and 21 with a jumper wire (GPIO 10 and 9: MOSI and MISO)."; then
        part "SPI over the wire" spi $spi
    fi
else
    say ""
    say "skip  SPI is off. To have it checked: sudo raspi-config nonint do_spi 0, then run this again"
fi

pwm=
for chip in /sys/class/pwm/pwmchip*; do
    [ -e "$chip/npwm" ] || continue
    case $(readlink -f "$chip/device") in *9c000.pwm*) continue ;; esac  # a Pi 5's fan
    pwm=$chip
    break
done
if [ -n "$pwm" ]; then
    part "PWM on $pwm" pwm "$pwm"
else
    say ""
    say "skip  hardware PWM is off. To have it checked: add the line dtoverlay=pwm-2chan to"
    say "      /boot/firmware/config.txt, restart the Pi and run this again"
fi

say ""
if [ $failed -eq 0 ]; then say "All checks passed."; else say "$failed part(s) failed."; fi
echo "The report is in $report"
[ $failed -eq 0 ]
