#!/usr/bin/env bash
# Compile and flash the CANserver master to a Node32s over USB.
#
#   ./flash.sh
#   ./flash.sh --compile-only
#   ./flash.sh --port /dev/cu.usbserial-0001
#
# When the upload says Connecting, hold the right IO0 boot button
# until the flash starts. This board does not auto-reset into the bootloader.

set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
SKETCH="$ROOT/CANserver-master/CANserver-master/CANserver"
FQBN="esp32:esp32:node32s:UploadSpeed=921600,FlashFreq=80,PartitionScheme=default,DebugLevel=none,EraseFlash=none"
BUILD="$ROOT/.flash-build"
LIBS="$BUILD/libraries"
CONFIG="$HOME/.arduinoIDE/arduino-cli.yaml"
ARDUINOJSON_VERSION="6.21.5"

COMPILE_ONLY=0
PORT="${PORT:-}"

usage() {
  cat <<'EOF'
Flash the CANserver master (Node32s) over USB.

  ./flash.sh                         compile and upload
  ./flash.sh --compile-only          compile only
  ./flash.sh --port /dev/cu.usbserial-0001

When upload prints Connecting, hold the right IO0 button until flashing starts.
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --compile-only) COMPILE_ONLY=1; shift ;;
    --port)
      [[ $# -ge 2 ]] || { echo "Missing value for --port" >&2; exit 2; }
      PORT="$2"
      shift 2
      ;;
    -h|--help) usage; exit 0 ;;
    *)
      echo "Unknown argument: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

find_cli() {
  if command -v arduino-cli >/dev/null 2>&1; then
    command -v arduino-cli
    return
  fi
  local bundled="/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli"
  if [[ -x "$bundled" ]]; then
    echo "$bundled"
    return
  fi
  echo "arduino-cli not found. Install Arduino IDE, or put arduino-cli on PATH." >&2
  exit 1
}

run_cli() {
  if [[ -f "$CONFIG" ]]; then
    "$CLI" --config-file "$CONFIG" "$@"
  else
    "$CLI" "$@"
  fi
}

sketchbook_libraries() {
  local user_dir=""
  if [[ -f "$CONFIG" ]]; then
    user_dir="$(awk '/^[[:space:]]*user:/{print $2; exit}' "$CONFIG")"
  fi
  if [[ -z "$user_dir" ]]; then
    user_dir="$HOME/Documents/Arduino"
  fi
  echo "$user_dir/libraries"
}

find_arduinojson() {
  local libroot header
  for libroot in "$(sketchbook_libraries)" "$HOME/Documents/Arduino/libraries" "$HOME/Arduino/libraries"; do
    [[ -d "$libroot" ]] || continue
    header="$(find "$libroot" -name ArduinoJson.h -print -quit 2>/dev/null || true)"
    if [[ -n "$header" ]]; then
      # Library root is the folder that contains library.properties, or src/.
      local dir
      dir="$(dirname "$header")"
      if [[ "$(basename "$dir")" == "src" ]]; then
        dir="$(dirname "$dir")"
      fi
      echo "$dir"
      return
    fi
  done
}

stage_library() {
  local name="$1"
  local src="$2"
  rm -rf "$LIBS/$name"
  ln -s "$src" "$LIBS/$name"
}

ensure_arduinojson() {
  local found
  found="$(find_arduinojson || true)"
  if [[ -n "$found" ]]; then
    echo "ArduinoJson: $found"
    stage_library "ArduinoJson" "$found"
    return
  fi

  local dest="$BUILD/ArduinoJson-$ARDUINOJSON_VERSION"
  if [[ ! -f "$dest/src/ArduinoJson.h" && ! -f "$dest/ArduinoJson.h" ]]; then
    echo "ArduinoJson was not found in the Arduino sketchbook."
    echo "Downloading ArduinoJson $ARDUINOJSON_VERSION into $dest"
    mkdir -p "$BUILD"
    local zip="$BUILD/ArduinoJson-$ARDUINOJSON_VERSION.zip"
    curl -fsSL -o "$zip" "https://github.com/bblanchon/ArduinoJson/archive/refs/tags/v${ARDUINOJSON_VERSION}.zip"
    rm -rf "$dest" "$BUILD/ArduinoJson-$ARDUINOJSON_VERSION-src"
    mkdir -p "$BUILD/ArduinoJson-$ARDUINOJSON_VERSION-src"
    unzip -q "$zip" -d "$BUILD/ArduinoJson-$ARDUINOJSON_VERSION-src"
    mv "$BUILD/ArduinoJson-$ARDUINOJSON_VERSION-src/ArduinoJson-$ARDUINOJSON_VERSION" "$dest"
    rm -rf "$BUILD/ArduinoJson-$ARDUINOJSON_VERSION-src" "$zip"
  fi
  echo "ArduinoJson: $dest"
  stage_library "ArduinoJson" "$dest"
}

detect_port() {
  if [[ -n "$PORT" ]]; then
    if [[ ! -e "$PORT" ]]; then
      echo "Serial port not found: $PORT" >&2
      exit 1
    fi
    echo "$PORT"
    return
  fi

  local ports=()
  local candidate
  shopt -s nullglob
  for candidate in /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART /dev/cu.wchusbserial* /dev/cu.usbmodem*; do
    [[ -e "$candidate" ]] && ports+=("$candidate")
  done
  shopt -u nullglob

  if [[ ${#ports[@]} -eq 1 ]]; then
    echo "${ports[0]}"
    return
  fi
  if [[ ${#ports[@]} -eq 0 ]]; then
    echo "No ESP32 serial port found. Plug in the CANserver USB cable and try again." >&2
    exit 1
  fi
  echo "Several serial ports are connected. Pass one with --port:" >&2
  printf '  %s\n' "${ports[@]}" >&2
  exit 1
}

CLI="$(find_cli)"

if [[ ! -f "$SKETCH/CANserver.ino" ]]; then
  echo "Sketch not found: $SKETCH/CANserver.ino" >&2
  exit 1
fi

mkdir -p "$LIBS" "$BUILD/master"
stage_library "esp32_can" "$ROOT/esp32_can-master"
stage_library "can_common" "$ROOT/can_common-master"
ensure_arduinojson

echo "Compiling CANserver for Node32s..."
if ! run_cli compile \
  --fqbn "$FQBN" \
  --warnings none \
  --build-path "$BUILD/master" \
  --library "$LIBS/esp32_can" \
  --library "$LIBS/can_common" \
  --library "$LIBS/ArduinoJson" \
  "$SKETCH"; then
  echo "Compile failed." >&2
  exit 1
fi

if [[ "$COMPILE_ONLY" -eq 1 ]]; then
  echo "Compile finished. Binary is in $BUILD/master"
  exit 0
fi

PORT="$(detect_port)"
if command -v lsof >/dev/null 2>&1; then
  busy="$(lsof -t "$PORT" 2>/dev/null || true)"
  if [[ -n "$busy" ]]; then
    echo "Serial port $PORT is already open:" >&2
    lsof "$PORT" >&2 || true
    echo "Close the Arduino serial monitor, then run ./flash.sh again." >&2
    exit 1
  fi
fi
echo
echo "Uploading to $PORT"
echo "When you see Connecting, hold the right IO0 button until the flash starts."
echo

if ! run_cli upload \
  --fqbn "$FQBN" \
  --port "$PORT" \
  --input-dir "$BUILD/master" \
  "$SKETCH"; then
  echo >&2
  echo "Upload failed. Hold the right IO0 button when Connecting appears, then run ./flash.sh again." >&2
  exit 1
fi

echo
echo "Flash finished. The CANserver should reboot and start its WiFi access point."
