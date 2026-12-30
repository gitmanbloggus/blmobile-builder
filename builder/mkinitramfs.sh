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
# a variant can bring its own /init (builder/initramfs/init.<variant>)
init="$here/initramfs/init"
[ -n "${VARIANT:-}" ] && [ -f "$here/initramfs/init.$VARIANT" ] && init="$here/initramfs/init.$VARIANT"
# kind: local mainline kernel refs ship drivers as modules and need
# init.mainline to load them and switch_root (unless a variant overrode).
if [ "$init" = "$here/initramfs/init" ]; then
	kref="$(sed -n 's/^CONFIG_BL_KERNEL_REF="\(.*\)"/\1/p' "$config" | head -n1)"
	if [ -n "$kref" ] && [ -f "$here/initramfs/init.mainline" ]; then
		kkind="$(awk -v id="$kref" '/^  - id: / { cur=$3 } cur == id && /^    kind: / { print $2; exit }' "$root/toolchain/kernel-refs.yml")"
		[ "$kkind" = "local" ] && init="$here/initramfs/init.mainline"
	fi
fi
echo "mkinitramfs.sh: /init from $(basename "$init")"
sed "s|@ROOT@|$defroot|" "$init" > "$stg/init"
chmod 755 "$stg/init"
for a in sh mount umount mdev switch_root sleep echo cat mknod dmesg ls grep tail \
	ln modprobe insmod depmod; do
	ln -sf busybox "$stg/bin/$a"
done

# kernels built outside this repo (kind: local) need their modules and
# helpers before the rootfs is mounted: the kernel step leaves them in
# initramfs-extra/ and modinst/.
if [ -d "$out/initramfs-extra" ]; then
	cp -a "$out/initramfs-extra/." "$stg/"
	if [ -d "$out/modinst/lib/modules" ]; then
		mkdir -p "$stg/lib"
		cp -a "$out/modinst/lib/modules" "$stg/lib/"
	fi
	echo "mkinitramfs.sh: + initramfs-extra, $(ls "$stg/lib/modules" 2>/dev/null) modules"
fi

# Buildroot-style overlays: board/<board>/overlay/initramfs/ first, then
# extra CONFIG_BL_INITRAMFS_OVERLAY directories (space-separated). Applied
# last so an overlay can replace /init or add files anywhere in the image.
board_ov="$root/board/$board/overlay/initramfs"
if [ -d "$board_ov" ]; then
	echo "mkinitramfs.sh: + overlay $board_ov"
	cp -a "$board_ov/." "$stg/"
fi
extra_ov="$(sed -n 's/^CONFIG_BL_INITRAMFS_OVERLAY="\(.*\)"/\1/p' "$config" | head -n1)"
for ov in $extra_ov; do
	case "$ov" in /*) ;; *) ov="$root/$ov" ;; esac
	[ -d "$ov" ] || { echo "mkinitramfs.sh: overlay not a directory: $ov" >&2; exit 1; }
	echo "mkinitramfs.sh: + overlay $ov"
	cp -a "$ov/." "$stg/"
done

(cd "$stg" && find . | cpio -o -H newc 2>/dev/null | gzip -9 > "$out/initramfs.cpio.gz")
rm -rf "$stg"
ls -la "$out/initramfs.cpio.gz"
echo OK
