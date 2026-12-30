# HTC Dream (trout)

T-Mobile G1 / ADP1. Qualcomm MSM7201A (ARM11 ARMv6, 528 MHz),
Adreno 130, 192 MB RAM, 256 MB NAND, microSD. No NAND flashing for
bring-up — `fastboot boot` only.

Provenance: vendored 2.6.32 GALOULA zImage + matching modules
(`bin/qcom/msm7201a/htc-dream/`, pinned in
`toolchain/kernel-refs.yml#trout-2.6.32-galoula`; upstream:
galoula.net HTC-DREAM-G1 Native_Debian tutorial). Replaces the
2.6.29-donut source build, whose framebuffer froze Xorg.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | ok         | `fastboot boot` boot.img; raw zImage alone hangs (needs kernel+ramdisk, trout header contract) |
| DISPLAY  | ok         | Xfbdev renders on the 2.6.32 GALOULA framebuffer (bl-xtest box on screen, Sep 2026); portrait fbcon kept as boot indicator, rotation off |
| TOUCH    | unverified | synaptics input check pending against the 2.6.32 input stack |
| GSM      | broken     | voice/radio out of scope; AMSS 6225 assumed |
| WIFI     | broken     | TI wl1251 deferred (compat backport or HTC tiwlan); per-device NVS, extract-only |
| AUDIO    | unverified | |
| KEYBOARD | partial    | Enter/Backspace fixed via full trout.kmap (Sep 2026); Alt sends no usable symbol — physical Alt may sit at an empty matrix position ((0,2)/(1,2)/(4,5)); hexdump event3 to identify |

## Notes

- Backlight patches (`drv/display/trout-panel/`) applied to source
  builds only; the vendored GALOULA kernel predates them — if the
  backlight boot-alive signal regresses, revisit against 2.6.32.
- fbcon runs portrait-only. Rotation stays off until a working boot
  exists to debug it against. The `fbcon=rotate` cmdline parameter is
  deliberately absent (without `ROTATION` it would be ignored anyway).
- Boot header contract: kernel `0x10008000`, ramdisk `0x11000000`,
  tags `0x10000100`, pagesize 2048, image ≤ 8 MB (raised from the lenny
  0x280000 boot-partition size for the 1.9 MB GALOULA zImage; still far
  below the ramdisk address).
- Memory map is GALOULA's (prebuilt): the old 2.6.29 policy (stock
  PMEM GPU1 8 MB + GPU0 7 MB carveouts, no RAM hack, `/dev/hw3d` +
  `/dev/pmem_gpu0/1`, IRQ 20) applied to source builds only — re-verify
  GPU nodes against a booted 2.6.32 before trusting them.
- Networking: `g_ether` on usb0 (`192.168.0.202/24`), SSH with legacy
  `+ssh-rsa` / `diffie-hellman-group14-sha1` flags.
- Backlight: `/sys/class/leds/lcd-backlight/brightness` (0–255).
- `arch: armv6` is the ARM11 highest tier (see `board/SPEC.md`),
  shared with `htc-hd2`. First ARM11 board in the tree.

## Xorg (msm DDX)

The fluxbox variant ships the full Xorg server + `xf86-video-msm`
(ARM11 no-neon build, DDX for the MSM framebuffer) +
`xf86-input-evdev` (all input via `10-evdev.conf` catchalls).
`Xfbdev` stays the default `X`; to run the msm path:

```sh
Xorg :0 -config /etc/X11/xorg.conf
```

(`xorg.conf` selects `Driver "msm"`; depth/mode come from the fb
probe.) If the screen misbehaves, compare against `Xfbdev` and check
`dmesg` for MSMFB ioctl errors — the DDX headers are quic-era while
the kernel is GALOULA 2.6.32 (see the recipe `files/PROVENANCE`).

## Variant `htc-dream/mainline` (mainline 7.4 kernel)

```sh
buildctl build htc-dream/mainline kernel image   # NO_KERNEL_BUILD=1 to skip the kernel rebuild
fastboot boot out/htc-dream-mainline/boot.img
```

Kernel: `toolchain/kernel-refs.yml#trout-7.4-mainline` (`kind: local`),
built by `../htcdreamfulldriverdecomp/dream-mainline/build.sh`
(override with `DREAM_MAINLINE=`). Rootfs: whatever is on SD p3 (no SD
image is built). Ramdisk: `builder/initramfs/init.mainline`, which
loads the kernel's modules, the USB gadget (`g_cdc`, fixed MACs
02:d7:ea:00:00:02 phone / :01 host), credits the RNG seed on the card,
puts the 7.4 modules on a tmpfs over `/lib/modules` and `switch_root`s.

Debug, on the kernel command line (`abootimg -u boot.img -c "cmdline=..."`):

- `rdbreak`: telnet (192.168.0.202, root, no password) and shells on
  UART3, the panel and USB serial before the root is mounted;
  `rdresume` boots on.
- `rdshell`: stay in the ramdisk.
- Any failure (no card, no init) also stays there with shells.

After the switch: `/lib/modules/initramfs/init.log` and
`/lib/modules/initramfs/reboot-bootloader` (back to fastboot, no keys).

| Part | State (2026-11-14) |
|------|--------------------|
| BOOT to blmobile | ok |
| USB net + SSH | ok (dropbear ready ~45 s after `fastboot boot`, needs the RNG seed) |
| TOUCH | ok (probes, reports touches; axis direction unchecked) |
| AUDIO, GPU, camera | not in the mainline kernel yet |

RNG: nothing feeds the 7.4 crng early, so without
`/var/lib/seedrng/seed.credit` on the card dropbear waits ~150 s for it.
The ramdisk refreshes the seed every boot; on a new card run `seedrng`
once in blmobile.
