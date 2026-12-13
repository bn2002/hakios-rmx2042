#!/bin/bash
# Flash one image to boot through fastbootd, reboot, and pull pstore the moment adb is up.
#   bash scripts/flash-and-watch.sh <image> [tag]
# The image must already carry the AVB footer (tools/chainboot.py avb_wrap) or LK drops to recovery.
set -e
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
IMG=${1:?usage: flash-and-watch.sh <image> [tag]}
TAG=${2:-run}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=$ROOT/logs/$TAG
mkdir -p "$OUT"

python3 - "$IMG" <<'EOF'
import struct,sys
d=open(sys.argv[1],'rb').read()
assert d[:8]==b'ANDROID!', 'not an Android boot image'
assert len(d)==32<<20, f'{len(d)} bytes: must be the full 32 MB partition'
assert d[-64:-60]==b'AVBf', 'no AVB footer: LK would read the stale one and drop to recovery'
_,_,orig,off,sz=struct.unpack_from('>IIQQQ',d[-64:],4)
assert d[off:off+4]==b'AVB0', f'footer points at {d[off:off+4]!r}, not a vbmeta'
print(f'image OK: {len(d)} bytes, original_image_size={orig}, vbmeta@{off} ({sz} bytes)')
EOF

[ "$(adb -s $S get-state 2>/dev/null)" = device ] || { echo "no adb device"; exit 1; }
adb -s $S reboot fastboot
# Realme's recovery (fastbootd) often does not enumerate until the cable is pulled and put back
for i in $(seq 1 240); do
  fastboot devices 2>/dev/null | grep -q $S && break
  [ $i = 30 ] && echo ">>> not in fastbootd yet: unplug and replug the USB cable (do not touch the recovery menu)"
  sleep 1
done
fastboot devices | grep -q $S || { echo "phone did not come up in fastbootd"; exit 1; }
fastboot -s $S flash boot "$IMG"
fastboot -s $S reboot
echo "rebooted; watching for adb..."
for i in $(seq 1 90); do
  A=$(adb devices 2>/dev/null | sed -n 2p)
  F=$(fastboot devices 2>/dev/null | head -1)
  U=$(ioreg -p IOUSB -w 0 2>/dev/null | grep -c 'class IOUSBHostDevice' || true)
  echo "t=$((i*2))s adb=[$A] fb=[$F] usb=$U"
  if echo "$A" | grep -q 'device$'; then
    echo "ADB_UP at t=$((i*2))s"
    sleep 3
    bash "$ROOT/scripts/pull-pstore.sh" "$OUT"
    exit 0
  fi
  sleep 2
done
echo "NO ADB after 180s -- phone may be in recovery; rescue is Windows BROM"
exit 1