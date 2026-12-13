# 2. Back up, root and fix USB

Everything from here on runs on the Mac:

```sh
git clone https://github.com/bn2002/hakios-rmx2042.git
cd hakios-rmx2042
```

## Android setup

1. Finish the Android setup wizard. Skip accounts, you do not need them.
2. Enable Developer options (Settings > About phone > tap *Version* 7 times) and turn on
   *USB debugging*.
3. Plug the phone in, accept the RSA prompt, and check:

   ```sh
   adb devices
   export HAKIOS_SERIAL=<serial from adb devices>
   ```

   Every script takes the phone's serial from `HAKIOS_SERIAL` and passes it to `adb -s` and
   `fastboot -s`, so a second device on the same machine is never touched. Keep it in your shell,
   not in a file.

## Stock boot image

Copy the `boot.img` from the Windows backup to `backup/partitions/boot.img`. It should be exactly
32 MiB (33554432 bytes). This file is your way back to stock and the source of the touch firmware.

## Root with Magisk

1. Install [Magisk](https://github.com/topjohnwu/Magisk/releases) (v31.1 was used).
2. Push the stock image, patch it in the Magisk app (*Install > Select and Patch a File*), pull
   the result back:

   ```sh
   adb push backup/partitions/boot.img /sdcard/Download/
   # patch it in the app, then:
   adb pull /sdcard/Download/magisk_patched-*.img backup/partitions/magisk_patched.img
   ```

3. Flash it. The RMX2042 is A-only and its fastboot is **fastbootd** (in recovery), not LK's
   bootloader fastboot:

   ```sh
   adb reboot fastboot
   fastboot -s $HAKIOS_SERIAL flash boot backup/partitions/magisk_patched.img
   fastboot -s $HAKIOS_SERIAL reboot
   ```

   If `fastboot devices` stays empty, unplug and replug the cable. Do not use the recovery menu.

4. Open Magisk and, under *Superuser*, allow the Shell. Check with
   `adb shell "su -c id"` (should print `uid=0`).

`backup/partitions/magisk_patched.img` is the base image the loader gets packed into for every run.

## Fix USB after reboot

Realme UI comes up in charge-only mode after a reboot: `ro.sys.usb.charging.only=yes` makes it
drop back to charging on every plug-in, and the `mtp,adb` setting is applied before the USB
service is ready. Without a fix you have to replug the cable and pick *File transfer* after every
run, and the scripts lose `adb` while they wait for the phone.

`android/magisk-usb-fix/` has two Magisk boot scripts: one clears the charging-only property
before the framework starts, the other sets the USB function through the framework once boot is
complete and cycles it if needed. Install them with:

```sh
android/magisk-usb-fix/install.sh
```

This makes adb come back on its own most of the time. When it does not, replug the cable and
select *File transfer*.

## mtkclient on macOS

Not needed for the normal flow, but if you want to try BROM from the Mac: upstream mtkclient
looks for `libusb-1.0.so` on macOS, which never exists, so USB is silently disabled.
`tools/mtkclient-macos-libusb.patch` loads the Homebrew `.dylib` instead, also under `sudo`:

```sh
git clone https://github.com/bkerler/mtkclient.git && cd mtkclient
git checkout f591dcffa90684ea6e6973c373dd06a8a0a5c640
git apply <path to hakios-rmx2042>/tools/mtkclient-macos-libusb.patch
```

The BROM handshake itself still failed on macOS during this port; use Windows for anything that
writes.

## Firmware

With root working, collect the firmware from your phone:

```sh
device/rmx2042/pull-firmware.sh
```

This copies the MT6631 CONNSYS firmware (Wi-Fi/Bluetooth) from `/vendor/firmware`, and extracts
the Novatek NT36525B touch firmware from the kernel inside your stock `boot.img` (the touch chip
has no flash and Android embeds its firmware in the kernel). It writes `device/rmx2042/fw-*/` and
`device/rmx2042/mtkloader/nvtfw.h`, all git-ignored.

Next: [build](03-build.md).
