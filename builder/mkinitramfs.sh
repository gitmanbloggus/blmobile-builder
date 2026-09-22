#!/bin/sh
# mkinitramfs.sh — build our own initramfs (no lenny, no android ramdisk).
# Staging: static busybox from the bpm repo + /init above.
# Output: out/<board>/initramfs.cpio.gz. POSIX sh, no root needed.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkinitramfs.sh: no $config" >&2; exit 1; }
board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkinitramfs.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }
command -v cpio >/dev/null || { echo "mkinitramfs.sh: host cpio missing" >&2; exit 1; }

device="$root/board/$board/device.yml"
out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

# board default root if cmdline parsing ever fails (from device.yml)
defroot="$(sed -n 's/^  cmdline:.*root=\([^ "]*\).*/\1/p' "$device" | head -n1)"
[ -n "$defroot" ] || defroot=/dev/mmcblk0p3

# busybox binary from the repo (static ARM)
bb=""
for sub in bpm-arm32l bpm-arm32; do
	if [ -f "$root/packages/repo/$sub/busybox/data.tar" ]; then
		bb="$root/packages/repo/$sub/busybox/data.tar"
		break
	fi
done
[ -n "$bb" ] || { echo "mkinitramfs.sh: no busybox in repo (build it first)" >&2; exit 1; }

stg="$out/initramfs-staging"
rm -rf "$stg"; mkdir -p "$stg/bin" "$stg/sbin" "$stg/proc" "$stg/sys" "$stg/dev" "$stg/newroot"
tar -xf "$bb" -C "$stg" ./bin/busybox
sed "s|@ROOT@|$defroot|" "$here/initramfs/init" > "$stg/init"
chmod 755 "$stg/init"
for a in sh mount umount mdev switch_root sleep echo cat mknod dmesg ls grep tail; do
	ln -sf busybox "$stg/bin/$a"
done

(cd "$stg" && find . | cpio -o -H newc 2>/dev/null | gzip -9 > "$out/initramfs.cpio.gz")
rm -rf "$stg"
ls -la "$out/initramfs.cpio.gz"
echo OK
