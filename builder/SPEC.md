# `builder/` — Image Builder

Kconfig-driven frontend (`make defconfig BOARD=<b>`) + shell scripts that
assemble the rootfs and pack boot/SD images. Reuses the downstream
kernel's Kconfig tools — never vendors them.

## Layout

```text
builder/
  SPEC.md
  Makefile           # defconfig/menuconfig/rootfs/image/sdcard targets
  Kconfig            # top menu (board, kernel ref, caps, boot flags)
  Kconfig.profiles   # minimal/phone/desktop + WM choice
  Kconfig.packages   # BL_PKG_* per package (+ X sections)
  Kconfig.board      # GENERATED from board/*/Kconfig (do not edit)
  Kconfig.pkgs       # GENERATED from packages/*/Kconfig (do not edit)
  configs/<board>[_<variant>]_defconfig
  scripts/kconfig-find.sh   # conf/mconf via KERNEL_SRC or system
  mkrootfs.sh        # rootfs from bpm repo + modules + authorized_keys
  mkimage.sh         # boot.img (trout header-clone contract) + full.img, or sd-boot bootfiles/
  mkinitramfs.sh     # our own initramfs (busybox + /init, no android/lenny)
  mk-haret-startup.sh # startup.txt for HaRET sd-boot boards (from device.yml)
  mk-sd.sh           # p1 FAT32 / p2 ext3 / p3 ext3 layout (--dev or --img)
  initramfs/init     # mdev + static nodes + mount root + switch_root
```

Packages, blobs, and drivers are pulled per-board. Blobs stay
extract-only (see `bin/`); GPL modules link from `drv/`.

`BOARD=` selects the board on the make command line. `VARIANT=`
selects a variant defconfig (`configs/<board>-<variant>_defconfig`,
e.g. `VARIANT=fluxbox` for `htc-dream-fluxbox`); `out/` and images
carry the `-<variant>` suffix. Profile rules: openbox/fluxbox on
>=64 MB boards, matchbox below; `device.yml` + defconfig record the
per-board convention, overridable in menuconfig.
