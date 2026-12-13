#!/system/bin/sh
# Magisk post-fs-data script: /data/adb/post-fs-data.d/usb-charge-only-off.sh
# Realme UI forces "charging only" on every plug-in while ro.sys.usb.charging.only=yes.
# Flip it before the framework starts so file transfer + adb stay the default.
resetprop ro.sys.usb.charging.only no
resetprop persist.sys.usb.config mtp,adb
