#!/bin/sh
# mk-sd.sh — lay the p1/p2/p3 SD layout and install the blmobile rootfs.
# Layout: p1 FAT32 (sdcard/compat — plus the sd-boot bootfiles:
# zImage + initramfs + startup.txt for HaRET boards), p2 ext3
# (spare/apps), p3 ext3 (rootfs).
# Two modes:
#   mk-sd.sh --dev /dev/sdX --yes      wipe a REAL card (needs root)
#   mk-sd.sh --img out/full.img [--size MB]   build an image file (needs root for loop/mount)
# POSIX sh only. Device wipes require --yes (or I_UNDERSTAND_THIS_WIPES_THE_DISK=1).
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mk-sd.sh: no $config" >&2; exit 1; }
board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mk-sd.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

dev=""; img=""; size_mb="${SD_SIZE_MB:-1024}"; yes="${I_UNDERSTAND_THIS_WIPES_THE_DISK:-}"
while [ $# -gt 0 ]; do
	case "$1" in
		--dev) dev="$2"; shift 2 ;;
		--img) img="$2"; shift 2 ;;
		--size) size_mb="$2"; shift 2 ;;
		--yes) yes=1; shift ;;
		-h|--help)
			echo "usage: mk-sd.sh --dev /dev/sdX --yes | --img out/full.img [--size MB] [--yes]"; exit 0 ;;
		*) echo "usage: mk-sd.sh --dev DISK --yes | --img FILE [--size MB]" >&2; exit 1 ;;
	esac
done
[ -n "$dev" ] || [ -n "$img" ] || { echo "mk-sd.sh: need --dev or --img" >&2; exit 1; }
[ -n "$dev" ] && [ -n "$img" ] && { echo "mk-sd.sh: --dev and --img are exclusive" >&2; exit 1; }

out="$root/out/$board${VARIANT:+-$VARIANT}"
tarball="$out/rootfs.tar.gz"
[ -f "$tarball" ] || { echo "mk-sd.sh: no $tarball (run make rootfs first)" >&2; exit 1; }

device="$root/board/$board/device.yml"
method="$(sed -n 's/^  method: //p' "$device" 2>/dev/null | head -n1)"
bootfiles=""
if [ "$method" = "sd-boot" ]; then
	bootfiles="$out/bootfiles"
	[ -d "$bootfiles" ] || { echo "mk-sd.sh: no $bootfiles (run make image first)" >&2; exit 1; }
fi
uboot_bootimg=""
if [ "$method" = "uboot" ]; then
	uboot_bootimg="$out/boot.img"
	[ -s "$uboot_bootimg" ] || { echo "mk-sd.sh: no $uboot_bootimg (run make image first)" >&2; exit 1; }
fi

for t in sfdisk mkfs.vfat mkfs.ext3 losetup; do
	command -v "$t" >/dev/null 2>&1 || { echo "mk-sd.sh: missing host tool: $t" >&2; exit 1; }
done

SIZE_P1=512
SIZE_P2=256

# partition-node helper: mmcblk/loop use pN suffix, sd/hd/vd use N
part() { # <disk> <n>
	case "$1" in
		/dev/mmcblk*|/dev/loop*) printf '%sp%s' "$1" "$2" ;;
		*) printf '%s%s' "$1" "$2" ;;
	esac
}

if [ -n "$dev" ]; then
	[ -b "$dev" ] || { echo "mk-sd.sh: $dev is not a block device" >&2; exit 1; }
	case "$dev" in
		/dev/sd[a-z]|/dev/hd[a-z]|/dev/vd[a-z]|/dev/mmcblk[0-9])
			;;
		*) echo "mk-sd.sh: target must be a whole disk, not a partition: $dev" >&2; exit 1 ;;
	esac
	[ "$yes" = "1" ] || { echo "mk-sd.sh: refusing to wipe $dev without --yes" >&2; exit 1; }
	echo "About to WIPE $dev -> p1 FAT32 ${SIZE_P1}MiB, p2 ext3 ${SIZE_P2}MiB, p3 ext3 (rest)"
	lsblk "$dev" || true
	echo "sleeping 5s — Ctrl-C to abort..."
	sleep 5
	wipefs -a "$dev"
	sfdisk "$dev" <<EOF2
label: dos
,${SIZE_P1}M,c
,${SIZE_P2}M,83
,,83
EOF2
	partprobe "$dev" || true
	sleep 2
	disk="$dev"
	cleanup=""
else
	[ "$yes" = "1" ] || echo "mk-sd.sh: writing image $img (${size_mb}MiB)"
	rm -f "$img"
	dd if=/dev/zero of="$img" bs=1M count="$size_mb" status=none
	sfdisk "$img" <<EOF2
label: dos
,${SIZE_P1}M,c
,${SIZE_P2}M,83
,,83
EOF2
	if loopdev="$(losetup -f --show -P "$img" 2>/dev/null)"; then
		disk="$loopdev"
		cleanup="$disk"
		echo "-- loop: $disk <- $img"
	else
		# Unprivileged image build: write filesystems at partition offsets
		# directly (mkfs.fat --offset, mke2fs -E offset / -d), no loop/mount.
		echo "-- no loop access; building image with offset mkfs (rootless)"
		total_sectors=$((size_mb * 2048))
		p1_start=2048
		p1_size=$((SIZE_P1 * 2048))
		p2_start=$((p1_start + p1_size))
		p2_size=$((SIZE_P2 * 2048))
		p3_start=$((p2_start + p2_size))
		p3_size=$((total_sectors - p3_start))
		mkfs.vfat -F 32 -n "BL-SD" --offset="$p1_start" "$img" $((p1_size / 2)) >/dev/null
		mke2fs -q -t ext3 -L "BL-APPS" -E offset=$((p2_start * 512)) -F "$img" $((p2_size / 2))
		mnt="$(mktemp -d "${TMPDIR:-/tmp}/blm-sd.XXXXXX")"
		# fakeroot lets tar restore root:root ownership and lets mke2fs -d
		# record those numeric owners without real root privileges.
		if command -v fakeroot >/dev/null 2>&1; then
			fakeroot -- sh -c 'tar -xzf "$1" -C "$2" --strip-components=1 --numeric-owner && mke2fs -q -t ext3 -L BL-ROOT -E offset=$3 -d "$2" -F "$4" $5' sh "$tarball" "$mnt" "$((p3_start * 512))" "$img" "$((p3_size / 2))"
		else
			tar -xzf "$tarball" -C "$mnt" --strip-components=1 --numeric-owner
			mke2fs -q -t ext3 -L "BL-ROOT" -E offset=$((p3_start * 512)) -d "$mnt" -F "$img" $((p3_size / 2))
		fi
		rm -rf "$mnt"
		if [ -n "$bootfiles" ] || [ -n "$uboot_bootimg" ]; then
			echo "mk-sd.sh: WARNING: rootless image mode cannot populate p1 FAT32 (bootfiles/uboot); mount full.img with root to add them" >&2
		fi
		echo "OK: $img"
		exit 0
	fi
fi

p1="$(part "$disk" 1)"; p2="$(part "$disk" 2)"; p3="$(part "$disk" 3)"
mkfs.vfat -F 32 -n "BL-SD" "$p1"
mkfs.ext3 -L "BL-APPS" "$p2"
mkfs.ext3 -L "BL-ROOT" "$p3"

mnt="$(mktemp -d "${TMPDIR:-/tmp}/blm-sd.XXXXXX")"
mount "$p3" "$mnt"
tar -xzf "$tarball" -C "$mnt" --strip-components=1 --numeric-owner
umount "$mnt"
# sd-boot (HaRET): bootfiles go to the p1 FAT32 root next to the
# stock-OS bootloader files (haret.exe itself is never committed).
if [ -n "$bootfiles" ]; then
	mount "$p1" "$mnt"
	cp "$bootfiles"/zImage "$bootfiles"/initramfs.cpio.gz "$bootfiles"/startup.txt "$mnt/"
	ls "$mnt"
	umount "$mnt"
	echo "-- bootfiles -> p1 (zImage + initramfs.cpio.gz + startup.txt)"
fi
# uboot (Motorola Backflip): U-Boot bootsel scans p1 FAT32 / and /boot
# for *.img with an ANDROID! header and boots them via bootm. Put our
# Android v0 boot.img at the p1 root.
if [ -n "$uboot_bootimg" ]; then
	mount "$p1" "$mnt"
	cp "$uboot_bootimg" "$mnt/boot.img"
	ls -l "$mnt/boot.img"
	umount "$mnt"
	echo "-- boot.img -> p1 (U-Boot bootsel)"
fi
rmdir "$mnt"
if [ -n "$cleanup" ]; then
	losetup -d "$cleanup"
	echo "-- detached $cleanup"
fi
blkid "$p1" "$p2" "$p3" 2>/dev/null || true
if [ -n "$img" ]; then echo "OK: $img"; else echo "OK: $dev (phone sees p1..p3 as /dev/mmcblk0p1..p3)"; fi
