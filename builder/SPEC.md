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
  mkrootfs.sh        # rootfs from bpm repo + modules + authorized_keys + overlays
  mkimage.sh         # boot.img (trout header-clone contract) + full.img, or sd-boot bootfiles/
  mkinitramfs.sh     # our own initramfs (busybox + /init, no android/lenny) + overlays
  mk-haret-startup.sh # startup.txt for HaRET sd-boot boards (from device.yml)
  mk-sd.sh           # p1 FAT32 / p2 ext3 / p3 ext3 layout (--dev or --img)
  initramfs/init     # mdev + static nodes + mount root + switch_root
```

Packages, blobs, and drivers are pulled per-board. Blobs stay
extract-only (see `bin/`); GPL modules link from `drv/`.

## Overlays

Buildroot-style directory overlays let a board or build add files without
touching package recipes or the shared init scripts:

- `board/<codename>/overlay/rootfs/` — copied into the rootfs tree after
  packages, kernel modules, cleanup and RPATH scrubbing. It can add or
  replace any file (for example `etc/rc.local.d/50-board.sh`).
- `board/<codename>/overlay/initramfs/` — copied into the initramfs
  staging tree after `/init`, busybox, modules and `initramfs-extra`. An
  `init` file here replaces the generated `/init`; other paths add or
  replace files.
- `CONFIG_BL_ROOTFS_OVERLAY` / `CONFIG_BL_INITRAMFS_OVERLAY` — optional
  space-separated lists of extra overlay directories. Relative paths are
  resolved from the repository root; absolute paths are allowed. They are
  applied after the board overlay, in listed order, so later directories
  override earlier ones.

Files are copied with `cp -a` (permissions and symlinks preserved); missing
directories named explicitly in the config are an error. Empty board
overlay directories may be omitted.

`BOARD=` selects the board on the make command line. `VARIANT=`
selects a variant defconfig (`configs/<board>-<variant>_defconfig`,
e.g. `VARIANT=fluxbox` for `htc-dream-fluxbox`); `out/` and images
carry the `-<variant>` suffix. Profile rules: openbox/fluxbox on
>=64 MB boards, matchbox below; `device.yml` + defconfig record the
per-board convention, overridable in menuconfig.
