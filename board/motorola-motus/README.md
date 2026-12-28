# Motorola Backflip (motus)

The Backflip uses an external MSM7201A mainline kernel tree and boots from
SD through U-Boot. Partition 1 is FAT32 and holds `boot.img`; partition 3 is
the Linux root filesystem. The default profile is a minimal ARMv6 userspace
with USB networking and Dropbear.

## Kernel and image

The `motus-7.4-mainline` ref expects the existing `backflip/mainline` checkout
under the sibling `htcdreamfulldriverdecomp` tree. Use `DREAM_MAINLINE` to set
the absolute path to `backflip/mainline` if it is elsewhere. The external
port must already be configured for Motus, with its ARMv6 cross compiler
and Dream build helpers available.

For a port tree that predates the charger fixes, apply
`toolchain/patches/motus-mainline-charging.patch` from the external tree's
top directory (`patch -p1`). It is an update for the existing port, not a
patch against vanilla Linux. It adds the thermal handoff, the USB current
advertisement, and matching module installation in `backflip/mainline/out/root`.

With the ARMv6 packages built, run:

```sh
./buildctl build motorola-motus kernel rootfs image
```

`out/motorola-motus/boot.img` is a U-Boot-compatible Android v0 image.
Use the matching `rootfs.tar.gz` to populate p3, and copy `boot.img` to the
root of the mounted FAT32 partition. To update a working installation,
keep its prior image with a non-`.img` suffix so it is not picked up by
U-Boot's image scanner.

## Charging checks

The charger hook starts with the other boot hooks and retries if the gauge
or modem RPC service is still coming up. The gadget advertises 500 mA and
the hook requests it only after USB configuration. The charger driver
forwards the BQ27505 temperature to the modem; if the gauge cannot be read,
it publishes Motorola's inhibit value.

Check `/var/log/motus-charger.log` (or
`/lib/modules/initramfs/motus-charger.log` with a read-only root) for
`UDC=configured cable=usb: request accepted`. Then check
`/sys/class/power_supply/bq27505-0/current_now` for net charging current.
On the tested reboot the request succeeded at 41 seconds and current
stayed positive in all 38 samples.

The UDC state does not identify a wall supply. The 1500 mA wall test mode
requires the explicit `motus.wall_charger=1` kernel command-line option
and a known dedicated wall supply.
