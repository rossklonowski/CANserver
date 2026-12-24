#!/bin/bash
# Copy fixed esp32_can sources into the Arduino IDE library path.
# Run this in Terminal.app if the agent cannot write Documents (macOS TCC).
set -euo pipefail
SRC="/Users/rossklonowski/projects/CANserver/esp32_can-master/src"
DST="/Users/rossklonowski/Documents/Arduino/libraries/esp32_can-master/src"
cp -f "$SRC/esp32_can_builtin.cpp" "$DST/esp32_can_builtin.cpp"
cp -f "$SRC/esp32_can.cpp" "$DST/esp32_can.cpp"
cp -f "$SRC/esp32_can.h" "$DST/esp32_can.h"
cp -f "$SRC/esp32_can_builtin_lowlevel.cpp" "$DST/esp32_can_builtin_lowlevel.cpp"
echo "Synced esp32_can fixes into:"
echo "  $DST"
grep -n "return ul_baudrate" "$DST/esp32_can_builtin.cpp"
grep -n "CAN1" "$DST/esp32_can.cpp" || true
