#!/bin/sh
# Builds vein-runner for the network test (net.py): the sketch as it is, except that its WiFi object is
# QEMU's Ethernet card and its Wire has a BME280 and a display on it (emu_wifi.h). Never for a board.
#
#   build.sh OUT_DIR [arduino-cli arguments, such as --config-file]
#
# FQBN picks the board; the default is a plain ESP32. The card's driver is ESP-IDF's, which the Arduino
# core leaves out; it is downloaded from the release the core is built on.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$1
shift
sketch=$out/vein-runner
mkdir -p "$sketch"
cp -r "$here/../../vein-runner/." "$sketch/"
cp "$here/emu_wifi.h" "$sketch/src/"

fetch() {  # NAME SHA256
    f=$out/$1
    [ -f "$f" ] || curl -fsS --retry 5 --retry-all-errors -o "$f" \
        "https://raw.githubusercontent.com/espressif/esp-idf/v6.1.1/components/esp_eth/src/openeth/$1"
    echo "$2  $f" | sha256sum -c --quiet
}
fetch esp_eth_mac_openeth.c 07c5a4d6a439387e7f8378556dc2052f4c5f3cdd963ac1fd6d88e3e40293d490
fetch openeth.h 0f93a3f976959195bed82d07c78e10bfda09c1ebbc7273681ca4870f925b2fb8
cp "$out/openeth.h" "$sketch/src/"
: > "$sketch/src/esp_openeth.h"
# When there is no memory for a frame, wait instead of logging without end.
{
    echo '#define CONFIG_ETH_USE_OPENETH 1'
    echo '#define CONFIG_ETH_OPENETH_DMA_RX_BUFFER_NUM 4'
    echo '#define CONFIG_ETH_OPENETH_DMA_TX_BUFFER_NUM 1'
    sed 's/ESP_LOGE(TAG, "no mem for receive buffer");/vTaskDelay(1);/' "$out/esp_eth_mac_openeth.c"
} > "$sketch/src/esp_eth_mac_openeth.c"
grep -q 'vTaskDelay(1);' "$sketch/src/esp_eth_mac_openeth.c"
{
    # The board's clock, as if NTP had answered: a day on, so that certificates made now are valid.
    echo "#define EMU_EPOCH $(($(date +%s) + 86400))"
    cat "$here/emu_wifi.cpp"
} > "$sketch/src/emu_wifi.cpp"

sed -i 's|^#include <WiFi.h>|#include "src/emu_wifi.h"|' "$sketch/vein-runner.ino"
sed -i 's|^#include <WiFi.h>|#include "emu_wifi.h"|' "$sketch/src/vein_board_arduino.cpp"
grep -q emu_wifi "$sketch/vein-runner.ino"
grep -q emu_wifi "$sketch/src/vein_board_arduino.cpp"

"${ARDUINO_CLI:-arduino-cli}" "$@" compile --fqbn "${FQBN:-esp32:esp32:esp32:PartitionScheme=huge_app,FlashMode=dio}" \
    --output-dir "$out/build" "$sketch"
