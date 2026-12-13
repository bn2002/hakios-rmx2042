# 4. Install and boot

Before starting you should have, from the previous steps:

- `backup/partitions/boot.img` (stock) and `backup/partitions/magisk_patched.img`
- Android rooted, `adb shell "su -c id"` returning `uid=0`
- `device/rmx2042/mtkloader/nvtfw.h` and `device/rmx2042/fw-connsys/`
- the kernel, `root.apfs` and `system.apfs` built
- `HAKIOS_SERIAL` and `THEOS` exported

## 1. Create the `xnusys` partition (once)

iOS's system image needs a partition of its own. `gpt-carve.py` takes 4 GiB off the end of
`userdata` and adds a partition called `xnusys` there. It only edits copies of the GPT on your
Mac; writing them back is a separate step.

> [!CAUTION]
> This rewrites the partition table and shrinks `userdata`. Afterwards Android's data partition
> has to be formatted. Make sure you have the BROM backup from step 1 before you do this.

Read both GPT copies off the phone:

```sh
mkdir -p backup/gpt
N=$(adb -s $HAKIOS_SERIAL shell "su -c 'cat /sys/block/mmcblk0/size'" | tr -d '\r')
echo "eMMC sectors: $N"
adb -s $HAKIOS_SERIAL shell "su -c 'dd if=/dev/block/mmcblk0 of=/data/local/tmp/gpt-primary.bin bs=512 count=64'"
adb -s $HAKIOS_SERIAL shell "su -c 'dd if=/dev/block/mmcblk0 of=/data/local/tmp/gpt-secondary.bin bs=512 skip=$((N-64)) count=64'"
adb -s $HAKIOS_SERIAL pull /data/local/tmp/gpt-primary.bin backup/gpt/
adb -s $HAKIOS_SERIAL pull /data/local/tmp/gpt-secondary.bin backup/gpt/
```

Make the new tables and check the output (it prints the old and new `userdata` and the new
`xnusys` ranges, and refuses if anything is in the way):

```sh
python3 device/rmx2042/tools/gpt-carve.py backup/gpt/gpt-primary.bin backup/gpt/gpt-secondary.bin $N
```

Write them back, then verify:

```sh
adb -s $HAKIOS_SERIAL push backup/gpt/gpt-primary.bin.new backup/gpt/gpt-secondary.bin.new /data/local/tmp/
adb -s $HAKIOS_SERIAL shell "su -c 'dd if=/data/local/tmp/gpt-primary.bin.new of=/dev/block/mmcblk0 bs=512 count=64 conv=notrunc && \
  dd if=/data/local/tmp/gpt-secondary.bin.new of=/dev/block/mmcblk0 bs=512 seek=$((N-64)) count=64 conv=notrunc && sync'"
adb -s $HAKIOS_SERIAL exec-out "su -c 'dd if=/dev/block/mmcblk0 bs=512 count=64 2>/dev/null'" > backup/gpt/verify-pri.bin
cmp backup/gpt/verify-pri.bin backup/gpt/gpt-primary.bin.new && echo "primary GPT OK"
```

Now reboot to recovery (`adb reboot recovery`), choose **Format data**, and boot Android again.
Formatting recreates the data filesystem at its new, smaller size. It also removes the Magisk app
and the USB fix: install them again (Magisk root itself lives in `boot` and survives).

Check the partition is there:

```sh
adb -s $HAKIOS_SERIAL shell "su -c 'ls -l /dev/block/by-name/xnusys'"
```

## 2. Write the iOS system image

```sh
device/rmx2042/tools/system-flash.sh
```

This pushes `third_party/hakios/userland/system.apfs` (2.3 GB) to `/data/local/tmp`, writes it to
`xnusys` with `dd`, and compares SHA-256 of the partition against the image. It needs 2.3 GB free
on `/data`. Repeat this step whenever you rebuild `system.apfs`.

## 3. First run

```sh
bash device/rmx2042/tools/build-test.sh run1
```

In one go this:

1. builds `mtkloader` with the default boot-args (`build-test.sh --args` prints them)
2. packs the kernel and `root.apfs` into `build-payload.bin`
3. packs loader + Android kernel + payload into your `magisk_patched.img`, padded to 32 MiB
   with a valid AVB footer (`xnu-flashed-slot_a.img`)
4. flashes `boot` through fastbootd and waits for Android
5. sets the boot flag and reboots into XNU
6. waits for the phone to return to Android and pulls the logs into `logs/run1/`

The phone shows the Apple logo, then the iOS home screen after roughly 60–100 seconds. XNU runs
for `XNU_SECS` (default 160) and then reboots into Android by itself. Holding power for 3 s also
returns to Android (`power_exit=3`).

If fastbootd does not show up within 30 s, unplug and replug the cable. Do not touch the recovery
menu.

Useful variables:

| Variable | Default | |
| --- | --- | --- |
| `XNU_SECS` | 160 | seconds before XNU hands back to Android. Runs of 120–600 s were tested |
| `XNU_ARGS` | see `--args` | kernel boot-args, replace the whole string to change them |
| `BOOT_IMG` | `backup/partitions/magisk_patched.img` | Android image the loader is packed into |
| `RAMDISK` | `third_party/hakios/userland/root.apfs` | small root image |

Example, a 10-minute session with the speaker test tone on:

```sh
XNU_SECS=600 XNU_ARGS="$(bash device/rmx2042/tools/build-test.sh --args) rmxaudio=2" \
  bash device/rmx2042/tools/build-test.sh run2
```

## 4. Booting iOS without a computer

After the first run, the loader stays in `boot`. Android boots normally on every power-on, and
iOS starts only when asked. To ask from the phone itself, install the **Boot iOS** app:

```sh
cd android/bootios
./build-apk.sh                    # needs a JDK and the Android SDK, see the script header
adb -s $HAKIOS_SERIAL install BootiOS.apk
```

Open it, tap *Check root* and allow it in Magisk, then tap **BOOT iOS**. The app writes
`DARWIN-REDWOOD:BOOT-XNU` to `/dev/pmsg0` and reboots; that is all `tools/boot-xnu.sh` does too.

The boot-args and the run time are compiled into the loader. To change them, run `build-test.sh`
again with new values.

## Going back to stock

Flash your Magisk image (or the untouched `boot.img`) back:

```sh
adb -s $HAKIOS_SERIAL reboot fastboot
fastboot -s $HAKIOS_SERIAL flash boot backup/partitions/magisk_patched.img
fastboot -s $HAKIOS_SERIAL reboot
```

`xnusys` can stay; it is not used by Android.

Next: [hardware and boot-args](05-hardware.md).
