#!/system/bin/sh
# Magisk service script: /data/adb/service.d/usb-mtp.sh
# After boot, set USB through the framework (a bare setprop is overridden by UsbDeviceManager),
# then cycle the config if the port still did not come up as mtp,adb.
until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 2; done
sleep 5
svc usb setFunctions mtp
sleep 3
[ "$(getprop sys.usb.state)" = "mtp,adb" ] || { setprop sys.usb.config none; sleep 2; setprop sys.usb.config mtp,adb; }
echo "$(date) usb: $(getprop sys.usb.state) charging.only=$(getprop ro.sys.usb.charging.only)" > /data/local/tmp/usb-mtp.last
