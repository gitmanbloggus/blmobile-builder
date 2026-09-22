#!/bin/sh
# Pack boot/rootfs images from .config + board/<codename>/device.yml. POSIX sh only.
set -eu

here="$(dirname "$0")"
root="$here/.."
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkimage.sh: no $config (run: make -C builder defconfig BOARD=<b>)" >&2; exit 1; }

board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkimage.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

device="$root/board/$board/device.yml"
kernel_ref="$(sed -n 's/^  ref: //p' "$device" 2>/dev/null | head -n1)"

# Trout (htc-dream) boot.img: clone the header from a PROVEN-BOOTING trout
# image, swap in our kernel + cmdline + our initramfs. Raw `fastboot boot
# zImage` hangs on the G1 logo — trout wants kernel+ramdisk together and
# the SPL is picky about header fields, so hand-written headers are out.
# Ramdisk defaults to OUR initramfs (builder/initramfs/); only legacy or
# stock ramdisks via explicit RAMDISK=/REF= (extract-only, never committed).
# Header bytes always come from HDR_REF (default: full-lenny known-good;
# header bytes only — no lenny code involved).
trout_bootimg() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	command -v abootimg >/dev/null || { echo "mkimage.sh: abootimg missing" >&2; return 1; }
	hdr="${HDR_REF:-/home/brewmasters/Projects/full-lenny-on-dream/out/boot-lenny.good-20260916.img}"
	refdir="$out/bootimg-ref"
	mkdir -p "$refdir"
	[ -f "$hdr" ] || { echo "mkimage.sh: no header donor $hdr (pass HDR_REF=)" >&2; exit 1; }
	(cd "$refdir" && abootimg -x "$hdr" >/dev/null) || return 1
	[ -f "$refdir/bootimg.cfg" ] || { echo "mkimage.sh: no header in $hdr" >&2; return 1; }
	if [ -n "${RAMDISK:-}" ]; then
		rd="$RAMDISK"
	elif [ -n "${REF:-}" ]; then
		(cd "$refdir" && abootimg -x "$REF" >/dev/null) || return 1
		rd="$refdir/initrd.img"
	else
		"$here/mkinitramfs.sh" || return 1
		rd="$out/initramfs.cpio.gz"
	fi
	[ -f "$rd" ] || { echo "mkimage.sh: no ramdisk $rd" >&2; return 1; }
	cmdline="$(sed -n 's/^  cmdline: //p' "$device" | head -n1 | tr -d '"')"
	[ -f "$out/boot.img" ] && cp "$out/boot.img" "$out/boot.img.prev"
	# KERNEL_ADDR override for base experiments (default: proven header).
	# Writes to boot-<addr>.img so variants coexist; main boot.img untouched.
	cfg="$out/bootimg.cfg"
	if [ -n "${KERNEL_ADDR:-}" ]; then
		kimg="$out/boot-$(echo "$KERNEL_ADDR" | sed 's/^0x//').img"
		grep -v '^bootsize' "$refdir/bootimg.cfg" | sed "s/^kerneladdr.*/kerneladdr = $KERNEL_ADDR/" > "$cfg"
	else
		kimg="$out/boot.img"
		grep -v '^bootsize' "$refdir/bootimg.cfg" > "$cfg"
	fi
	abootimg --create "$kimg" -f "$cfg" -k "$zimg" -r "$rd" || return 1
	abootimg -u "$kimg" -c "cmdline=$cmdline" || return 1
	info="$(abootimg -i "$kimg")"
	echo "$info"
	# trout header contract: pagesize/ramdisk/tags always verified;
	# kernel addr verified only for the default base (experiments vary it).
	for want in "page size  = 2048 bytes" "ramdisk: *0x11000000" "tags: *0x10000100"; do
		echo "$info" | grep -qE "$want" || { echo "mkimage.sh: VERIFY FAIL [$want]" >&2; return 1; }
	done
	if [ -z "${KERNEL_ADDR:-}" ]; then
		echo "$info" | grep -qE "kernel: *0x10008000" || { echo "mkimage.sh: VERIFY FAIL [kernel addr]" >&2; return 1; }
	else
		khex="$(echo "$KERNEL_ADDR" | tr 'A-Z' 'a-z')"
		echo "$info" | grep -qF "kernel:       $khex" || echo "mkimage.sh: note: custom kernel addr (experimental)" >&2
	fi
	total="$(stat -c%s "$kimg")"
	[ "$total" -le 2621440 ] || { echo "mkimage.sh: VERIFY FAIL image $total bytes" >&2; return 1; }
	echo "VERIFY OK: $total bytes"
	echo "-- boot.img -> $kimg (trout, header from $(basename "$hdr"), ramdisk $(basename "$rd"))"
}

if grep -q '^CONFIG_BL_BOOT_IMG=y' "$config"; then
	if [ "$kernel_ref" = "trout-2.6.29-donut" ]; then
		trout_bootimg
	else
		echo "-- boot.img -> $out/boot.img (stub: mkbootimg zImage+initramfs)"
		: > "$out/boot.img"
	fi
fi
if grep -q '^CONFIG_BL_SD_IMG=y' "$config"; then
	# Full SD image (p1 FAT32 / p2 ext3 / p3 ext3 rootfs). Needs root
	# for loop/mount; override size with SD_SIZE_MB=.
	"$here/mk-sd.sh" --img "$out/full.img"
fi
if grep -q '^CONFIG_BL_REPRODUCIBLE=y' "$config"; then
	(cd "$out" && sha256sum boot.img full.img pkglist.txt 2>/dev/null || sha256sum boot.img pkglist.txt) > "$out/SHA256SUMS" 2>/dev/null || true
	echo "-- wrote $out/SHA256SUMS"
fi
echo OK
