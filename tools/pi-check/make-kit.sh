#!/bin/sh
# Packs the Raspberry Pi test for people without Blood: pi_test.sh and the program it runs.
#
#   tools/pi-check/make-kit.sh OUT.tar.gz
#
# Needs blood, clang, lld and gcc-aarch64-linux-gnu, or a 64-bit Pi.
set -eu
[ $# -eq 1 ] || { echo "usage: $0 OUT.tar.gz" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
repo=$here/../..
case $1 in /*) out=$1 ;; *) out=$PWD/$1 ;; esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
kit=$tmp/vein-pi-test
mkdir "$kit"
# generic: a Pi 4 or older has no Armv8.2, Blood's default.
(cd "$repo" && BLOOD_CPU=generic blood build picheck.main --target aarch64-linux-gnu -o "$kit/picheck" > /dev/null)
cp "$here/pi_test.sh" "$repo/LICENSE" "$kit/"
git -C "$repo" describe --tags --always > "$kit/VERSION" 2>/dev/null || echo unknown > "$kit/VERSION"
chmod +x "$kit/pi_test.sh" "$kit/picheck"
tar czf "$out" --owner=0 --group=0 -C "$tmp" vein-pi-test
echo "made $out"
