# Balloon Linux Mobile (blmobile)

postmarketOS-like distro for legacy ARM devices (ARM7TDMI/ARM9,
32 MB RAM minimum). HTC Dream (ARMv6/ARM11) is a documented exception.

## Layout

- `toolchain/` — pinned compilers + downstream kernel refs (no vendored source)
- `packages/` — recipes built by `packages/build.sh` into a bpm repo
- `builder/` — Kconfig frontend + rootfs/boot/SD image scripts
- `board/` — hardware truth per device (`device.yml` authoritative)
- `drv/` — open driver patches/modules (counterpart to `bin/`)
- `bin/` — closed-blob manifests, extract-only (no binaries committed)
- `bpm ->` external symlink (package manager, never vendored)
- `bootstrap/` — numbered scripts that regenerate this whole tree

## Rebuild from scratch

```sh
sh bootstrap/rebuild-all.sh        # layout + data + scripts, verifies patches
sh bootstrap/rebuild-all.sh --full # + clone kernel, build toolchain (slow)
```

## Device bring-up (trout)

```sh
eval "$(toolchain/env.sh --arch armv6 --board htc-dream)"
sh toolchain/fetch.sh --ref trout-2.6.29-donut
sh toolchain/build-kernel.sh --board htc-dream
packages/build.sh --arch armv6 vital
make defconfig BOARD=htc-dream && make rootfs image
fastboot boot out/htc-dream/boot.img   # RAM-boot only, never flash (S-ON)
```

## Rules

- Downstream kernels, SHA-pinned; soft-float EABI; `-Os`; BusyBox+musl
  (armv6 Dream uses static busybox via the arm32l fallback repo for now).
- No glibc/systemd/Python in base. Kconfig never overrides device.yml.
- fbcon stays ON (portrait, no rotation): backlight + on-screen logs
  are the boot-alive witnesses.

## buildctl

One frontend instead of bare make (variant always travels with the spec):

```sh
buildctl boards
buildctl build htc-dream/fluxbox          # defconfig + rootfs + image
buildctl build htc-dream kernel packages  # named steps (all = everything)
buildctl install htc-dream/fluxbox /mnt/p3
buildctl boot htc-dream/fluxbox           # fastboot boot (RAM only, never flash)
buildctl ssh htc-dream
buildctl serve 8000                       # host repo for on-device bpm over usb0
```
