# QEMU ARM (versatilepb)

Emulated ARM926EJ-S (`armv5te`), PL110 640x480, PL181 MMC, smc91x net,
128 MB RAM. Boots without any hardware:

```sh
buildctl build qemu-arm            # defconfig + rootfs + image
buildctl boot qemu-arm             # qemu-system-arm, serial on stdio
```

Full command (what `buildctl boot` runs):

```sh
qemu-system-arm -M versatilepb -m 128 -kernel out/qemu-arm/zImage \
  -initrd out/qemu-arm/initramfs.cpio.gz -sd out/qemu-arm/full.img \
  -append "console=ttyAMA0,115200n8 root=/dev/mmcblk0p3 rootdelay=2" \
  -nographic
```

Log in on the serial console. Networking is the emulated smc91x
(`eth0`, DHCP/static via the rootfs hooks); add usermode NAT with
`BL_BOARD_QEMU_EXTRA_ARGS="-net nic -net user,hostfwd=tcp::2222-:22"`
and `ssh -p 2222 root@localhost` from the host.

## Port template

This board doubles as the new-port template: copy `board/qemu-arm/`
to `board/<codename>/`, edit `device.yml`, add
`builder/configs/<codename>[_<variant>]_defconfig`, and add the kernel
ref to `toolchain/kernel-refs.yml`. `board/SPEC.md` documents every
`device.yml` key.

## Status

| Part     | State      | Notes |
|----------|------------|-------|
| BOOT     | unverified | direct `-kernel`/`-initrd`, no boot.img; needs a built 2.6.32 tree + qemu on the host |
| DISPLAY  | unverified | PL110 fbcon under graphics mode; `-nographic` runs serial-only |
| INPUT    | unverified | emulated PS/2 kbd/mouse |
| NET      | unverified | smc91x via `-net`; dropbear over it planned |
| MMC      | unverified | PL181 MMCI, `full.img` via `-sd` lands on mmcblk0p1..p3 |

## Notes

- `method: qemu` builds no `boot.img` and no `bootfiles/` — `mkimage`
  only refreshes the initramfs and prints the run command.
- `arch: armv5te` is the ARM9 tier; musl userland, no blobs (`blobs: []`).
