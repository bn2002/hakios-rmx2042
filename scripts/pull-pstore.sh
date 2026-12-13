#!/bin/bash
# Pull every pstore record into a directory. The loader's lines land in the highest-numbered
# console-ramoops-N: Android's printk wraps the 256 KB zone and pstore splits the wrapped-out
# old part into its own record, so console-ramoops-0 alone is only Android's own log.
#   bash scripts/pull-pstore.sh <outdir>
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
OUT=${1:?usage: pull-pstore.sh <outdir>}
mkdir -p "$OUT"
# capture the list first: adb shell reads stdin, so calling it inside `while read` would eat the list
FILES=$(adb -s $S shell 'su -c ls /sys/fs/pstore/' 2>/dev/null | tr -d '\r')
for f in $FILES; do
  [ -n "$f" ] || continue
  adb -s $S shell "su -c cat /sys/fs/pstore/$f" > "$OUT/$f" 2>/dev/null < /dev/null
done
adb -s $S shell 'su -c id; getprop sys.boot_completed; getprop ro.boot.bootreason' > "$OUT/state.txt" 2>&1
echo "--- $OUT ---"
ls -la "$OUT"
echo "--- loader/XNU lines (all console records, in order) ---"
for f in $(ls "$OUT"/console-ramoops-* 2>/dev/null | sort -t- -k3 -n); do
  strings -n 3 "$f" | grep -aiE 'boot:|starting Android|mtkloader|Darwin|XNU|panic|fault|watchdog|framebuffer|boot-args|md0|timers|core is running' || true
done