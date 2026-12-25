#!/bin/sh
# Builds a Blood program for vein-runner (WebAssembly on a microcontroller).
#
#   tools/build-mcu.sh mculamp.vein_main lamp.wasm
#
# ENTRY is the program's `@export("vein_main")` function. The result has no SIMD (wasm3 has
# none), a 16 KiB stack (VEIN_STACK_SIZE to change), and is optimised for size.
set -eu
if [ $# -ne 2 ]; then
    echo "usage: $0 ENTRY OUT.wasm" >&2
    exit 2
fi
here=$(cd "$(dirname "$0")" && pwd)
BLOOD_CPU=-mno-simd128 BLOOD_WASM_LD="$here/wasm-ld-mcu" \
    blood build "$1" --target wasm32-unknown-unknown --emit cdylib --opt z -o "$2"
