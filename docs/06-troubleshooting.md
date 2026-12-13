# 6. Troubleshooting and recovery

## The phone boots into Realme UI Recovery after flashing

The 32 MiB `boot` partition must end with an AVB footer that points at a real vbmeta. An image
shorter than the partition leaves the old footer in place, LK parses garbage and drops to
recovery. `tools/chainboot.py` pads the image to 32 MiB and writes a correct footer; if you pack
images yourself, use it. `scripts/flash-and-watch.sh` checks the footer before flashing.

To get out: reboot to fastbootd from recovery and flash `backup/partitions/magisk_patched.img`.

## `fastboot boot` does not work

Expected. Realme's fastbootd rejects `fastboot boot` ("Unrecognized command boot") and
`fastboot reboot bootloader` just starts Android. Every test has to flash `boot`.

## fastbootd never shows up

Unplug and replug the cable. The recovery's USB often does not enumerate until you do. Leave the
recovery menu alone.

## adb is gone after a run

Realme UI comes back in charge-only mode. Install the USB fix from
[02-backup-and-root.md](02-backup-and-root.md#fix-usb-after-reboot), or replug and pick
*File transfer*.

If `logs/<tag>/` only has `state.txt`, adb dropped right when the boot request was sent. Run
`device/rmx2042/tools/boot-xnu.sh` by hand, wait for Android, then `scripts/pull-pstore.sh`.

## The log has no loader lines

Android's printk fills the 256 KB console zone in about 25 s and overwrites the loader's output.
The packer adds `loglevel=0` to Android's command line (`CHAINBOOT_EXTRA_CMDLINE`) to prevent that.
Look in every `console-ramoops-N`, not only `-0`.

## Only the Apple logo

- `cpus=1`: SpringBoard waits on backboardd forever. Use `cpus=4`.
- `system.apfs` in `xnusys` does not match your build: run `tools/system-flash.sh` again.
- After rebuilding `root.apfs` you must also rebuild the payload. `build-test.sh` does this; if you
  run `xnu-cycle.sh` directly it uses the old `build-payload.bin`.

## Touch does nothing

`nvtfw.h` must come from your own phone (`pull-firmware.sh`). The log should show
`touch: Novatek NT36525B, firmware 0x4/0xfb, reset state 0xa3`. A reset state outside
`0xA0..0xAF` means the firmware upload failed.

## Wi-Fi shows one bar

Known. SpringBoard computes bars from wifid's `ScaledRSSI`, which is only refreshed on link
events. The driver re-sends link-up with the current RSSI 4 s after association and then every
20 s if the bar count changes. A proper fix needs the periodic LQM events (145/39) a real iPhone
sends.

## Settings are not saved

The eMMC driver is read-only on purpose, and `/private/var` is a RAM filesystem created at every
boot.

## The phone does not boot at all

MediaTek phones are very hard to hard-brick: the boot ROM runs first and cannot be overwritten.
On Windows, with the `windows-unlock` folder:

1. Enter BROM: phone off, hold both volume keys, plug in (see [01-unlock.md](01-unlock.md)).
   `UsbDkController -n` should list `0x0E8D 0x0003`.
2. Write back what you changed, from the backup:

   ```bat
   cd mtkclient
   python mtk.py w boot ..\backup\boot.img
   python mtk.py w lk ..\backup\lk.img
   python mtk.py w recovery ..\backup\recovery.img
   python mtk.py w vbmeta ..\backup\vbmeta.img
   python mtk.py w dtbo ..\backup\dtbo.img
   ```

3. Lost IMEI or no signal: restore `nvram`, `nvdata`, `protect1`, `protect2` the same way.
4. To relock the bootloader: `python mtk.py da seccfg lock` (only with fully stock partitions).

If you changed the GPT, write back the original `backup/gpt/gpt-primary.bin` and
`gpt-secondary.bin` from Android with root, the same way they were written in
[04-install-and-boot.md](04-install-and-boot.md), then format data.
