#!/bin/sh
# mk-sd.sh — lay the p1/p2/p3 SD layout and install the blmobile rootfs.
# Layout: p1 FAT32 (sdcard/compat), p2 ext3 (spare/apps), p3 ext3 (rootfs).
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
	disk="$(losetup -f --show -P "$img")"
	cleanup="$disk"
	echo "-- loop: $disk <- $img"
fi

p1="$(part "$disk" 1)"; p2="$(part "$disk" 2)"; p3="$(part "$disk" 3)"
mkfs.vfat -F 32 -n "BL-SD" "$p1"
mkfs.ext3 -L "BL-APPS" "$p2"
mkfs.ext3 -L "BL-ROOT" "$p3"

mnt="$(mktemp -d "${TMPDIR:-/tmp}/blm-sd.XXXXXX")"
mount "$p3" "$mnt"
tar -xzf "$tarball" -C "$mnt" --strip-components=1 --numeric-owner
umount "$mnt"
rmdir "$mnt"
if [ -n "$cleanup" ]; then
	losetup -d "$cleanup"
	echo "-- detached $cleanup"
fi
blkid "$p1" "$p2" "$p3" 2>/dev/null || true
if [ -n "$img" ]; then echo "OK: $img"; else echo "OK: $dev (phone sees p1..p3 as /dev/mmcblk0p1..p3)"; fi
