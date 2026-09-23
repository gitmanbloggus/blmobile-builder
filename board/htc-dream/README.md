# HTC Dream (trout)

T-Mobile G1 / ADP1. Qualcomm MSM7201A (ARM11 ARMv6, 528 MHz),
Adreno 130, 192 MB RAM, 256 MB NAND, microSD. No NAND flashing for
bring-up — `fastboot boot` only.

Provenance: `full-lenny-on-dream` (2.6.29-donut trout tree,
`toolchain/configs/msm7201a-trout.config` is its kernel fragment).

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | ok         | `fastboot boot` boot.img; raw zImage alone hangs (needs kernel+ramdisk, trout header contract) |
| DISPLAY  | partial    | portrait fbcon kept as boot indicator (logs + backlight = alive); rotation off, MDP22 kept for X later |
| TOUCH    | unverified | synaptics-i2c-rmi enabled, input check pending |
| GSM      | broken     | voice/radio out of scope; AMSS 6225 assumed |
| WIFI     | broken     | TI wl1251 deferred (compat backport or HTC tiwlan); per-device NVS, extract-only |
| AUDIO    | unverified | |
| KEYBOARD | partial    | Enter/Backspace fixed via full trout.kmap (Sep 2026); Alt sends no usable symbol — physical Alt may sit at an empty matrix position ((0,2)/(1,2)/(4,5)); hexdump event3 to identify |

## Notes

- Backlight patches (`drv/display/trout-panel/`) are always applied:
  backlight changes are a primary boot-alive signal, do not remove.
- fbcon runs portrait-only. Rotation stays off until a working boot
  exists to debug it against. The `fbcon=rotate` cmdline parameter is
  deliberately absent (without `ROTATION` it would be ignored anyway).
- Boot header contract: kernel `0x10008000`, ramdisk `0x11000000`,
  tags `0x10000100`, pagesize 2048, image ≤ 0x280000.
- Stock GPU carveouts kept (PMEM GPU1 8 MB + GPU0 7 MB) — no RAM hack.
  GPU nodes: `/dev/hw3d`, `/dev/pmem_gpu0`, `/dev/pmem_gpu1`, IRQ 20.
- Networking: `g_ether` on usb0 (`192.168.0.202/24`), SSH with legacy
  `+ssh-rsa` / `diffie-hellman-group14-sha1` flags.
- Backlight: `/sys/class/leds/lcd-backlight/brightness` (0–255).
- `arch: armv6` is a documented exception to the ARM7TDMI/ARM9 scope
  (see `board/SPEC.md`).
