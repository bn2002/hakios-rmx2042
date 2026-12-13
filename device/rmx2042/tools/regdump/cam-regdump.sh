#!/bin/bash
# Dump the camera receiver's registers twice while Android streams a camera, for tools/camfront.py.
#   cam-regdump.sh <outdir>
# Open the stock camera app on the camera you want (front or rear) before running this, and keep
# the viewfinder on screen. Two passes (r1_, r2_) let camfront.py tell counters from settings.
set -e
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
OUT=${1:?usage: cam-regdump.sh <outdir>}
HERE="$(cd "$(dirname "$0")" && pwd)"
[ -x "$HERE/regdump" ] || bash "$HERE/build.sh"
mkdir -p "$OUT"
adb -s "$S" push "$HERE/regdump" /data/local/tmp/regdump >/dev/null
# MIPI analog (csi0..2), ISP top, cam clock gates, SENINF, CAMSV
REGIONS="11c10000:6000 15022000:5000 1a003000:1000 1a004000:1000 1a005000:1000 1a040000:8000
	1a050000:1000 1a051000:1000 1a052000:1000 1a053000:1000 1a054000:1000 1a055000:1000"
for pass in r1 r2; do
	for r in $REGIONS; do
		a=${r%:*} n=${r#*:}
		adb -s "$S" shell "su -c '/data/local/tmp/regdump /dev/camera-isp 0x$a 0x$n /data/local/tmp/${pass}_$a.bin'"
		adb -s "$S" exec-out "su -c 'cat /data/local/tmp/${pass}_$a.bin; rm /data/local/tmp/${pass}_$a.bin'" > "$OUT/${pass}_$a.bin"
	done
	sleep 1
done
ls -l "$OUT"
