# `board/` — Board Ports

One directory per supported device. This is where hardware truth lives.

## Layout

```text
board/
  SPEC.md
  <codename>/
    device.yml    # hardware truth (required)
    Kconfig       # tunables (optional, sourced via builder/Kconfig.board)
    README.md     # bring-up status
    blobs/        # board-specific extract-only firmware (optional)
```

## `device.yml` spec (v1)

```yaml
codename: openmoko-neo
marketing_name: Neo 1973
soc: s3c2410
arch: armv5te            # armv4t|armv5te (arm32l repo); armv6 allowed as
                         # documented exception (htc-dream, arm32 repo)
ram_mb: 32
kernel:
  ref: s3c24xx-2.6.32   # id in toolchain/kernel-refs.yml
  defconfig: s3c2410_defconfig
  fragment: toolchain/configs/s3c2410-neo.config  # optional
  cmdline: "console=ttySAC0 mem=32M"
boot:
  method: nand-boot     # or fastboot (trout), sd-boot, nor-boot
  base: "0x30008000"    # load address for mkimage
  pagesize: 512
partitions:
  boot: { size_mb: 4 }
  system: { size_mb: 32 }
display: { width: 240, height: 320, panel: topoly-td028ttec1 }
input: [gpio-keys, s3c2410-ts]
serial: ttySAC0
blobs: [samsung-s3c2410-fw]
```

## Rules

1. `codename` is lowercase kebab-case. It is the directory name, the
   `BOARD=` value, and the `configs/<codename>[_<variant>]_defconfig` prefix.
2. `arch` must be `armv4t` or `armv5te`. `armv6` is allowed only as a
   documented exception with justification in the board README
   (current: `htc-dream` — MSM7201A is ARM11/ARMv6, needed as the only
   real test hardware available).
3. `kernel.ref` must exist in `toolchain/kernel-refs.yml`.
4. `cmdline` root device must match the `mk-sd.sh` layout for the board.
5. Board READMEs track bring-up status honestly: ok / partial /
   unverified / broken per subsystem.
