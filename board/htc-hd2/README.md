# HTC HD2 (leo)

HTC HD2. Qualcomm QSD8250 (Scorpion, built here as ARM11/ARMv6 userland —
highest tier, backward compatible), Adreno 200, 448 MB RAM, 512 MB ROM,
4.3" 480x800 capacitive, microSDHC. SD-boot via HaRET: `zImage` +
`initramfs.cpio.gz` + `startup.txt` on the p1 FAT32 partition, `haret.exe`
run from the stock OS (no NAND flashing for bring-up).

Provenance: `leo-2.6.32-froyo` MSM tree (`htcleo_defconfig` +
`toolchain/configs/qsd8250-leo.config` fragment). Addresses/IDs below are
first-boot guesses — confirm against a booting kernel before trusting them.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | unverified | HaRET sd-boot: p1 FAT32 carries zImage + initramfs.cpio.gz + startup.txt (mtype 2524, ramaddr 0x11800000); p3 ext3 rootfs |
| DISPLAY  | unverified | portrait fbcon kept as boot indicator (logs + backlight = alive); rotation off |
| TOUCH    | unverified | atmel-mxt assumed, input check pending |
| GSM      | broken     | voice/radio out of scope |
| WIFI     | broken     | BCM4329 deferred; per-device NVS, extract-only |
| AUDIO    | unverified | |
| KEYBOARD | unverified | on-screen/volume keys only; hexdump event nodes to identify |

## Notes

- fbcon runs portrait-only. Rotation stays off until a working boot
  exists to debug it against.
- Boot files (`out/htc-hd2/bootfiles/`) are generated from
  `device.yml` by `builder/mk-haret-startup.sh`: `startup.txt` sets
  `mtype 2524`, `ramaddr 0x11800000`, `ramsize 0x1E400000`,
  `initrd_offset 0x00a00000` (leo HaRET convention — confirm on
  hardware). Copy the three files to the p1 FAT32 root next to
  `haret.exe`, run it from the stock OS.
- No `boot.img` is built for this board (`CONFIG_BL_BOOT_IMG` unset).
- Networking plan: `g_ether` on usb0 (`192.168.0.203/24`), SSH with legacy
  `+ssh-rsa` flags (same as trout).
- `arch: armv6` is the ARM11 highest tier (see `board/SPEC.md`). ARM7/ARM9
  (`armv4t`/`armv5te`) builds of some software may fail where this board
  passes.
