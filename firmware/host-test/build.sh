#!/bin/sh
# Builds vein-sim: vein-runner's portable core (wasm3 + vein_host + vein_proto) on a
# simulated board, compiled with the same limits wasm3 uses on microcontrollers. Only src/ is
# on the include path, as in an Arduino build of the sketch.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../vein-runner/src"
out="${1:-$here/vein-sim}"
[ $# -gt 0 ] && shift
# Anything after the output path goes to the compiler, such as -DM3_HAS_TAIL_CALL=0.
${CC:-cc} -O2 -std=gnu11 -w "$@" \
    -Dd_m3HasPosixHost=0 -Dd_m3MaxFunctionStackHeight=256 -Dd_m3CodePageAlignSize=1024 \
    -I"$src" -I"$here" \
    "$here/main.c" "$here/sim_board.c" "$src/vein_host.c" "$src/vein_proto.c" "$src"/wasm3/*.c \
    -lm -lpthread -o "$out"
echo "built $out"
