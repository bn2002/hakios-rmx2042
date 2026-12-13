#!/bin/bash
# Wait for adb after a reboot, then pull every pstore record.
#   bash scripts/watch-pstore.sh <outdir> [iterations]
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
OUT=${1:?usage: watch-pstore.sh <outdir> [iterations]}
N=${2:-120}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
for i in $(seq 1 $N); do
  A=$(adb devices 2>/dev/null | sed -n 2p)
  F=$(fastboot devices 2>/dev/null | head -1)
  U=$(ioreg -p IOUSB -w 0 2>/dev/null | grep -c 'class IOUSBHostDevice' || true)
  echo "t=$((i*3))s adb=[$A] fb=[$F] usb=$U"
  if echo "$A" | grep -q 'device$'; then
    echo "ADB_UP at t=$((i*3))s"
    sleep 4
    bash "$ROOT/scripts/pull-pstore.sh" "$OUT"
    exit 0
  fi
  sleep 3
done
echo "NO ADB after $((N*3))s"
exit 1