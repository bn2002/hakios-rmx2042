# Third-party sources

Two HakiOS trees are included here so the project builds from a single clone. Both are trimmed
to what this port uses, and the changes made for the Realme 6i are already applied. Each keeps
its own README and license terms (MIT for tools and userland, APSL 2.0 for the XNU patch and the
files derived from it).

## hakios

- Upstream: <https://github.com/oosexgang/hakios-xnu-kernel>, branch `mtk`
- Commit: [`a962798`](https://github.com/oosexgang/hakios-xnu-kernel/commit/a962798418fa1ebaa06554a69955803860907c6b)
- Used for: the iOS userland build (`userland/`), fetching iOS 16.5 (`ios165/`), the userland
  cross toolchain (`xnu-deps/`), the payload packer (`xnuloader/`)

Included: `ios165/`, `tools/`, `userland/`, `xnu-deps/`, `xnuloader/`, `xnu-env.sh`, the README
files and `docs/*.md`.

Left out: `prebuilt/` (binaries), `uefi/` (Qualcomm UEFI blobs for another phone), `qemu/`,
`wifi/`, `mtkloader/` (replaced by `device/rmx2042/mtkloader`), `xnu/` (the kernel is built from
hakios-lancelot), the `xl*`/`mkxnuimg*` fastboot helpers, all images under `docs/`, and
`docs/4pda-post.md`.

Changes:

| File | Change |
| --- | --- |
| `userland/build.sh` | `MESA_OUT=` to use a Mesa built in another tree; `OSMESA_EXT=1` to keep `libOSMesa` in the system image and only a symlink in the 32 MB boot image |
| `tools/mesa/darwin-etime.patch` | new: makes Mesa's meson check for `ETIME` by compiling instead of running a cross-compiled binary |
| `xnu/files/bsd/dev/redwood_focaltech_fw.h` | vendor touch firmware replaced by a 4-byte placeholder (only used on a Qualcomm phone) |
| `mtkloader/touchfw.h` | removed (Infinix touch firmware) |

## hakios-lancelot

- Upstream: <https://github.com/RichkovGit/hakios-lancelot>
- Commit: [`5adbcea`](https://github.com/RichkovGit/hakios-lancelot/commit/5adbcea4fe1354c087af81b6ae45fcb11e70466e)
- Used for: the XNU kernel (`xnu/` + `xnu-build.sh`) and Mesa (`tools/mk-mesa.sh`)

Included: `xnu/`, `xnu-deps/`, `tools/`, `xnu-build.sh`, `xnu-env.sh`, the README files and
`docs/*.md`.

Left out: `userland/`, `ios165/`, `xnuloader/`, `mtkloader/`, `uefi/`, `qemu/`, `wifi/`, `prebuilt/`,
the fastboot helpers, and upstream's release notes (`docs/4pda-post.md`, `docs/codex-publish-prompt.md`,
`docs/lancelot-release-*.md`).

The kernel is kept the way upstream keeps it: `xnu/redwood.patch` (changes to Apple's files) and
`xnu/files/` (new files). `xnu/apply.sh` fetches Apple's
[xnu-8796.121.2](https://github.com/apple-oss-distributions/xnu/tree/xnu-8796.121.2) and applies
both; `xnu/export.sh` writes a modified tree back.

Changes for the Realme 6i (all in `xnu/`):

| File | Change |
| --- | --- |
| `files/bsd/dev/redwood_nvt.c` | new: Novatek NT36525B touch driver over SPI2 (`touchscreen=4`) |
| `files/bsd/dev/redwood_rmxaudio.c` | new: MT6358 codec + SIA8101 amp, test tone and PCM over AFE DL1 (`rmxaudio=`) |
| `files/bsd/dev/redwood_rmxcam.c` | new: probes both camera sensors, streams the S5KGM1SP (`rmxcam=`) |
| `files/bsd/dev/redwood_mtkcam.c` | adapted from the Infinix front camera driver: OV16A1Q, VCAMA1/VCAMD rails, GPIO23 removed (it is touch reset here) |
| `files/bsd/dev/redwood_mtkbatt.c` | battery percentage on this phone's gauge, `cell_uah=` |
| `files/bsd/dev/redwood_mtkkeys.c` | power/volume through the PMIC on this board (`buttons=3`, `power_exit=`) |
| `files/bsd/dev/redwood_apple80211.c` | re-sends link-up with current RSSI so SpringBoard can show Wi-Fi bars |
| `files/bsd/dev/redwood_connsys.c`, `redwood_mtkwifi.c` | CONNSYS wake handling (`connsys_wake=1`) |
| `files/bsd/dev/redwood_input.c`, `files/bsd/sys/redwood_input.h` | registers the new drivers |
| `files/iokit/Kernel/MiniIOMobileFramebuffer.cpp` | `fbfit=3`, page flipping on the 720×1600 panel |
| `files/osfmk/arm64/loader_return.c` | hands the log back to the loader on return |
| `files/bsd/dev/redwood_focaltech_fw.h` | 4-byte placeholder (upstream git-ignores the real one, so a clean clone did not build) |
| `redwood.patch` | `bsd/conf/files` entries for the new drivers |
| `tools/mesa/darwin-etime.patch` | same Mesa fix as above |

Not included: the camera register tables `redwood_mtkcam_jn1.h`, `redwood_mtkcam_rx.h` and
`redwood_rmxcam_gm1.h`. They are generated from Realme's kernel source and your own phone (see
`docs/05-hardware.md`); the drivers compile without them.
