#!/bin/sh
# Builds the ESP32's program, and loads it onto the ESP32 when a port is given: ./flash.sh [PORT]
# The port is for example COM6 on Windows, /dev/ttyUSB0 on Linux or /dev/cu.usbserial-0001 on a Mac.
# Stop wait_move.py and the like first: only one program can use the cable.
cd "$(dirname "$0")" || exit 1
for pio in .venv/bin/pio .venv/Scripts/pio.exe pio; do [ -x "$pio" ] && break; done
export PLATFORMIO_SETTING_ENABLE_TELEMETRY=no PYTHONIOENCODING=utf-8
if [ -n "$1" ]; then
  exec "$pio" run -d firmware -t upload --upload-port "$1"
fi
exec "$pio" run -d firmware
