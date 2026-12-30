# Balloon Linux Mobile (blmobile)

postmarketOS-like distro for legacy ARM devices (ARM7TDMI/ARM9/ARM11,
32 MB RAM minimum). ARM11 (`armv6`) is the highest/preferred tier
(`htc-dream`, `htc-hd2`); ARM7/ARM9 builds can hit issues with software
that assumes ARMv6+.

## Layout

- `toolchain/` — pinned compilers + downstream kernel refs (no vendored source)
- `packages/` — recipes built by `packages/build.sh` into a bpm repo
- `builder/` — Kconfig frontend + rootfs/boot/SD image scripts
- `board/` — hardware truth per device (`device.yml` authoritative) and optional `overlay/{rootfs,initramfs}/` trees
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
sh toolchain/fetch.sh --ref trout-2.6.32-galoula   # prebuilt: verifies vendored files, nothing to clone
sh toolchain/build-kernel.sh --board htc-dream     # stages vendored zImage + modules (no compilation)
packages/build.sh --arch armv6 vital
make defconfig BOARD=htc-dream && make rootfs image
fastboot boot out/htc-dream/boot.img   # RAM-boot only, never flash (S-ON)
```

## No hardware? Use qemu-arm

```sh
buildctl build qemu-arm   # defconfig + rootfs + image (versatilepb, ARM926EJ-S)
buildctl boot qemu-arm    # qemu-system-arm, serial console on stdio
```

`qemu-arm` is also the port template: copy `board/qemu-arm/` to start
a new device port (see `board/SPEC.md`).

## Rules

- Downstream kernels, SHA-pinned; soft-float EABI; `-Os`; BusyBox+musl
  (armv6 boards use static busybox via the arm32l fallback repo for now).
- No glibc/systemd/Python in base (armv6 userland itself is period
  armel/glibc — see `toolchain/toolchains.yml`). Kconfig never overrides device.yml.
- fbcon stays ON (portrait, no rotation): backlight + on-screen logs
  are the boot-alive witnesses.
