#!/bin/sh
# Packs the board test into a zip that needs only Python: board_test.py, the firmware and the example
# programs, built.
#
#   tools/board-test/make-kit.sh FIRMWARE_DIR OUT.zip
#
# FIRMWARE_DIR holds the release's vein-runner-*.bin and .uf2 files. Needs blood and wasm-ld for the programs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
[ $# -eq 2 ] || { echo "usage: $0 FIRMWARE_DIR OUT.zip" >&2; exit 2; }
work=$(mktemp -d)
kit=$work/vein-board-test
mkdir -p "$kit/firmware" "$kit/programs"
cp "$here/board_test.py" "$here/README.txt" "$root/firmware/emu-test/board.py" "$root/firmware/host-test/stress_wasm.py" "$root/LICENSE" "$kit/"
for f in "$1"/vein-runner-*.bin "$1"/vein-runner-*.uf2; do
    [ ! -f "$f" ] || cp "$f" "$kit/firmware/"
done
rm -f "$kit"/firmware/*-core3.bin
(cd "$root" && git describe --tags --always --dirty 2> /dev/null || echo unknown) > "$kit/VERSION"
cd "$root"
for p in mcublink mculamp mcuweather mcuparking mcunet mcutoggle mcuknob mcuclock mcubench; do
    tools/build-mcu.sh "$p.vein_main" "$kit/programs/$p.wasm" > /dev/null
done
out=$(python3 -c 'import os, sys; print(os.path.abspath(sys.argv[1]))' "$2")
(cd "$work" && python3 -c 'import shutil, sys; shutil.make_archive(sys.argv[1][:-4], "zip", ".", "vein-board-test")' "$out")
rm -r "$work"
echo "made $out"
