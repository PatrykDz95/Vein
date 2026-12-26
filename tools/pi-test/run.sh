#!/bin/sh
# Vein's Linux backends on an emulated Raspberry Pi: boots Ubuntu's Raspberry Pi kernel in QEMU
# and runs pitest (main.blood) in it, against the Pi's own GPIO, I2C, SPI and PWM drivers.
#
#   tools/pi-test/run.sh [pi3] [pi4]     # both by default, about a minute each
#
# Needs blood, clang, lld and gcc-aarch64-linux-gnu (for its libraries), qemu-system-aarch64 9.0
# or newer (or set QEMU to a command that runs it), fdtput (device-tree-compiler), dpkg-deb, zstd,
# cpio and curl. The kernel and an arm64 busybox and libc are downloaded once into .vein/pi-test/.
#
# What the emulation leaves out: a Pi 5; the Pi 4's PWM and the interrupts of its I2C and SPI, so
# those run on the Pi 3; the SPI chip select and DMA; I2C repeated starts; pulls on the Pi's own
# pins (gpio-sim has them); and anything about timing or voltage.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=$repo/.vein/pi-test
qemu=${QEMU:-qemu-system-aarch64}
[ $# -gt 0 ] || set -- pi3 pi4
mkdir -p "$work/deb"

# From Ubuntu 24.04's release pocket, whose files never change or go away.
fetch() {  # SHA256 PATH
    f=$work/deb/$(basename "$2")
    [ -f "$f" ] || curl -fsS --retry 5 --retry-all-errors -o "$f" "http://ports.ubuntu.com/ubuntu-ports/pool/main/$2"
    echo "$1  $f" | sha256sum -c --quiet
}
kernel=6.8.0-1004-raspi
fetch 1f0cfaf7579e6c3d134595599a45c7ab4d57f95a9ec5ab77ca15fd3e1f252838 l/linux-raspi/linux-image-${kernel}_6.8.0-1004.4_arm64.deb
fetch 380e28811620738bc0b1d3e528f9b9b3831259158403f36600e3537ff65c5888 l/linux-raspi/linux-modules-${kernel}_6.8.0-1004.4_arm64.deb
fetch 1a8c03948f99dfbb90efd93d9214418b416ac0737ed4c90938ebbcd645f10682 b/busybox/busybox-static_1.36.1-6ubuntu3_arm64.deb
fetch 04d7cb73e608b41713b63ef915577f7f5d75e95b1b33174e82e05687fdb6cfaf g/glibc/libc6_2.39-0ubuntu8_arm64.deb

root=$work/root
if [ ! -f "$root/unpacked" ]; then
    for d in "$work"/deb/*.deb; do dpkg-deb -x "$d" "$root"; done
    touch "$root/unpacked"
fi
image=$work/Image
[ -f "$image" ] || gzip -dc "$root/boot/vmlinuz-$kernel" > "$image"

# A Pi 4 or older has no Armv8.2, so not Blood's default CPU.
(cd "$repo" && BLOOD_CPU=generic blood build pitest.main --target aarch64-linux-gnu -o "$work/pitest")
# The test for people with a Pi, as they get it.
"$repo/tools/pi-check/make-kit.sh" "$work/vein-pi-test.tar.gz"

ram=$work/initramfs
mkdir -p "$ram/bin" "$ram/lib/aarch64-linux-gnu" "$ram/dev" "$ram/proc" "$ram/sys" "$ram/mod" "$ram/etc"
echo "pi:x:1000:1000::/:/bin/sh" > "$ram/etc/passwd"
cp "$here/init" "$ram/init"
chmod +x "$ram/init"
cp "$work/pitest" "$ram/bin/pitest"
tar xzf "$work/vein-pi-test.tar.gz" -C "$ram"
cp -L "$root/usr/bin/busybox" "$ram/bin/busybox"
cp -L "$root/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1" "$ram/lib/"
cp -L "$root/usr/lib/aarch64-linux-gnu/libc.so.6" "$ram/lib/aarch64-linux-gnu/"
for m in spi/spidev spi/spi-bcm2835 gpio/gpio-sim pwm/pwm-bcm2835 i2c/i2c-mux i2c/busses/i2c-bcm2835; do
    zstd -dqf "$root/lib/modules/$kernel/kernel/drivers/$m.ko.zst" -o "$ram/mod/$(basename "$m").ko"
done

# The SPI flash's contents, which pitest expects: byte i is i * 7 + 3.
[ -f "$work/flash.bin" ] || python3 -c "
import sys
sys.stdout.buffer.write(bytes((i * 7 + 3) % 256 for i in range(65536)) + bytes(32 * 1024 * 1024 - 65536))
" > "$work/flash.bin"

# boot NAME MACHINE DEVICE_TREE PARTS
boot() {
    dtb=$work/$1.dtb
    log=$work/$1.log
    cp "$root/lib/firmware/$kernel/device-tree/broadcom/$3" "$dtb"
    # As dtparam=i2c_arm=on, dtparam=spi=on and dtoverlay=pwm-2chan in config.txt would.
    for p in $4; do
        case $p in
            i2c) fdtput -t s "$dtb" /soc/i2c@7e804000 status okay ;;
            spi) fdtput -t s "$dtb" /soc/spi@7e204000 status okay ;;
            pwm) fdtput -t s "$dtb" /soc/pwm@7e20c000 status okay ;;
        esac
    done
    # Bluetooth would keep the UART, and QEMU's SPI has no DMA requests.
    fdtput -r "$dtb" /soc/serial@7e201000/bluetooth
    fdtput -d "$dtb" /soc/spi@7e204000 dmas dma-names
    echo "$4" > "$ram/parts"
    (cd "$ram" && find . | cpio -o -H newc --quiet | gzip -1) > "$work/initramfs.gz"
    echo "== $1"
    # shellcheck disable=SC2086
    timeout 400 $qemu -M "$2" -kernel "$image" -dtb "$dtb" -initrd "$work/initramfs.gz" \
        -device tmp105,bus=i2c-bus.1,address=0x48 \
        -device at24c-eeprom,bus=i2c-bus.1,address=0x50,rom-size=256 \
        -device ds1338,bus=i2c-bus.1,address=0x68 \
        -drive "file=$work/flash.bin,format=raw,if=none,id=flash,readonly=on" -device w25q256,bus=spi,drive=flash \
        -append "console=ttyAMA1,115200 rdinit=/init panic=-1 quiet maxcpus=1" \
        -display none -serial stdio -monitor none -no-reboot < /dev/null > "$log" 2>&1 || true
    tr -d '\r' < "$log" | sed -n '/^===/,$p' | grep -v "reboot: Power down\|kvm: exiting"
    for p in $4; do
        if ! tr -d '\r' < "$log" | grep -q "^=== $p passed"; then
            echo "$1: $p did not pass; the whole log is $log" >&2
            failed=1
        fi
    done
    # What the kit skips it says, and passes: it has to find what there is.
    for p in $4; do
        case $p in i2c) off="I2C is off" ;; spi) off="SPI is off" ;; pwm) off="hardware PWM is off" ;; *) continue ;; esac
        if grep -q "skip  $off" "$log"; then
            echo "$1: the kit did not find $p; the whole log is $log" >&2
            failed=1
        fi
    done
}

failed=0
for pi in "$@"; do
    case $pi in
        pi3) boot pi3 raspi3b bcm2710-rpi-3-b.dtb "gpio sim i2c spi pwm pwm-user kit" ;;
        pi4) boot pi4 raspi4b bcm2711-rpi-4-b.dtb "gpio sim kit" ;;
        *) echo "run.sh: pi3 or pi4, not $pi" >&2; exit 2 ;;
    esac
done
[ $failed -eq 0 ] && echo "the emulated Raspberry Pi passed"
exit $failed
