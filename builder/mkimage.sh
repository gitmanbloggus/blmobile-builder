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
method="$(sed -n 's/^  method: //p' "$device" 2>/dev/null | head -n1)"

# Trout (htc-dream) boot.img: clone the header from a PROVEN-BOOTING trout
# image, swap in the board kernel (built or prebuilt zImage) + cmdline +
# our initramfs. Raw `fastboot boot
# zImage` hangs on the G1 logo — trout wants kernel+ramdisk together and
# the SPL is picky about header fields, so hand-written headers are out.
# Ramdisk defaults to OUR initramfs (builder/initramfs/); only legacy or
# stock ramdisks via explicit RAMDISK=/REF= (extract-only, never committed).
# Header bytes always come from HDR_REF. Search order (first hit wins):
#   1. $HDR_REF env override,
#   2. $root/tools/<basename> (transplant target for the full-lenny-on-trout
#      required files — drop the known-good image at
#      tools/boot-lenny.good-20260916.img and the absolute path below
#      stops mattering),
#   3. the legacy full-lenny-on-trout checkout path,
#   4. out/<board>/boot.img.prev (an earlier build of the board) when 3 is gone.
# Header bytes only — no lenny code involved).
trout_bootimg() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	command -v abootimg >/dev/null || { echo "mkimage.sh: abootimg missing" >&2; return 1; }
	hdr=""
	if [ -n "${HDR_REF:-}" ]; then
		hdr="$HDR_REF"
	elif [ -f "$root/tools/boot-lenny.good-20260916.img" ]; then
		hdr="$root/tools/boot-lenny.good-20260916.img"
	elif [ ! -f "/home/brewmasters/Projects/full-lenny-on-dream/out/boot-lenny.good-20260916.img" ] &&
	     [ -f "$root/out/$board/boot.img.prev" ]; then
		# the board's own earlier image (built from that donor) when the
		# donor is gone; .prev, so a broken new boot.img never donates
		hdr="$root/out/$board/boot.img.prev"
	else
		hdr="/home/brewmasters/Projects/full-lenny-on-dream/out/boot-lenny.good-20260916.img"
	fi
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
	# Size cap is for RAM-boot headroom below the ramdisk address, not a
	# partition size: 8 MB leaves ample margin (kernel 0x10008000 vs
	# ramdisk 0x11000000). Raised from the lenny 0x280000 boot-partition
	# size when trout moved to the 1.9 MB GALOULA zImage.
	[ "$total" -le 8388608 ] || { echo "mkimage.sh: VERIFY FAIL image $total bytes" >&2; return 1; }
	echo "VERIFY OK: $total bytes"
	echo "-- boot.img -> $kimg (trout, header from $(basename "$hdr"), ramdisk $(basename "$rd"))"
}

# Leo (htc-hd2) sd-boot: no boot.img — HaRET boots raw zImage +
# initramfs off the p1 FAT32 partition (see board/SPEC.md sd-boot
# contract). Stage out/<board>/bootfiles/: exactly what mk-sd.sh (or
# buildctl install --fat) copies to p1.
leo_bootfiles() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	"$here/mkinitramfs.sh" || return 1
	"$here/mk-haret-startup.sh" || return 1
	bf="$out/bootfiles"
	rm -rf "$bf"; mkdir -p "$bf"
	cp "$zimg" "$bf/zImage"
	cp "$out/initramfs.cpio.gz" "$bf/initramfs.cpio.gz"
	cp "$out/startup.txt" "$bf/startup.txt"
	echo "-- bootfiles -> $bf/ (zImage + initramfs.cpio.gz + startup.txt for HaRET)"
}

# Motorola Backflip / U-Boot boards: Android v0 boot.img loaded by
# U-Boot bootsel from p1 FAT32 / or /boot
# (fatload mmc 0:1 ${loadaddr} <file> && bootm ${loadaddr}).
# Header contract per backflip/mainline/mkbootimg.py: page 2048,
# base 0x10000000, kernel 0x10008000, ramdisk 0x11000000,
# second 0x10f00000, tags 0x10000100, header name motus-mainline.
# Packed in pure Python so no abootimg/mkbootimg host tool is needed;
# values come from board/<b>/device.yml boot:.
uboot_bootimg() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	"$here/mkinitramfs.sh" || return 1
	rd="$out/initramfs.cpio.gz"
	[ -f "$rd" ] || { echo "mkimage.sh: no ramdisk $rd" >&2; return 1; }
	cmdline="$(sed -n 's/^  cmdline: *"\([^"]*\)".*/\1/p' "$device" | head -n1)"
	bget() { sed -n "s/^  $1: *//p" "$device" | head -n1 | sed 's/ *#.*$//' | tr -d '"'; }
	base="$(bget base)"; kernel_addr="$(bget kernel)"; ramdisk="$(bget ramdisk)"
	second="$(bget second)"; tags="$(bget tags)"; pagesize="$(bget pagesize)"
	name="$(bget name)"
	[ -n "$base" ] || base="0x10000000"
	[ -n "$kernel_addr" ] || kernel_addr="$base"
	[ -n "$ramdisk" ] || ramdisk="0x11000000"
	[ -n "$second" ] || second="0x10f00000"
	[ -n "$tags" ] || tags="0x10000100"
	[ -n "$pagesize" ] || pagesize=2048
	[ -n "$name" ] || name="motus-mainline"
	[ -f "$out/boot.img" ] && cp "$out/boot.img" "$out/boot.img.prev"
	python3 - "$zimg" "$rd" "$out/boot.img" "$cmdline" "$base" "$kernel_addr" \
		"$ramdisk" "$second" "$tags" "$pagesize" "$name" <<'PY' || return 1
import hashlib, struct, sys
(kpath, rpath, out, cmdline, base, kaddr, raddr, saddr, taddr, page, name) = sys.argv[1:]
page = int(page, 0)
base, kaddr, raddr, saddr, taddr = (int(x, 0) for x in (base, kaddr, raddr, saddr, taddr))
kernel = open(kpath, "rb").read()
ramdisk = open(rpath, "rb").read()
second = b""
cmd = cmdline.encode()
if len(cmd) > 511:
    sys.exit("mkimage.sh: cmdline too long for the 512-byte boot header")
if len(name.encode()) > 15:
    sys.exit("mkimage.sh: boot image header name too long (max 15 bytes)")
if page < 2048 or (page & (page - 1)):
    sys.exit("mkimage.sh: pagesize must be a power of two >= 2048")

def pad(b):
    return b + b"\0" * (-len(b) % page)

sha = hashlib.sha1()
for blob in (kernel, ramdisk, second):
    sha.update(blob)
    sha.update(struct.pack("<I", len(blob)))
hdr = struct.pack("<8s10I16s512s32s",
                  b"ANDROID!",
                  len(kernel), kaddr,
                  len(ramdisk), raddr,
                  len(second), saddr,
                  taddr, page, 0, 0,
                  name.encode(), cmd.ljust(512, b"\0"), sha.digest())
img = pad(hdr) + pad(kernel) + pad(ramdisk) + pad(second)
open(out, "wb").write(img)

# Verify the packed header and offsets before reporting success.
h = img[:page]
magic, ksize, kaddr2, rsize, raddr2, ssize, saddr2, taddr2, pg, ver, osver, nm, cm, digest = \
    struct.unpack("<8s10I16s512s32s", h[:608])
assert magic == b"ANDROID!", "bad magic"
assert (ksize, kaddr2, rsize, raddr2, ssize, saddr2, taddr2, pg) == \
       (len(kernel), kaddr, len(ramdisk), raddr, 0, saddr, taddr, page), "header mismatch"
assert ver == 0 and osver == 0, "not Android v0 header"
assert nm.split(b"\0", 1)[0] == name.encode(), "name mismatch"
assert cm.split(b"\0", 1)[0] == cmd, "cmdline mismatch"
assert len(img) == page + len(pad(kernel)) + len(pad(ramdisk)) + len(pad(second)), "image size mismatch"
assert img[page:page + len(kernel)] == kernel, "kernel payload mismatch"
off = page + len(pad(kernel))
assert img[off:off + len(ramdisk)] == ramdisk, "ramdisk payload mismatch"
off += len(pad(ramdisk))
assert img[off:off + len(second)] == second, "second payload mismatch"
v = hashlib.sha1()
for blob in (kernel, ramdisk, second):
    v.update(blob); v.update(struct.pack("<I", len(blob)))
assert v.digest() == digest[:20] and digest[20:] == b"\0" * 12, "id SHA1 mismatch"
print(f"-- boot.img -> {out} (uboot Android v0, {len(img)} bytes, name {name}, cmdline: {cmdline})")
PY
	total="$(stat -c%s "$out/boot.img")"
	[ "$total" -le 16777216 ] || { echo "mkimage.sh: VERIFY FAIL image $total bytes" >&2; return 1; }
	echo "VERIFY OK: $total bytes"
}

# QEMU (qemu-arm): no boot.img, no bootfiles — qemu loads -kernel
# -initrd directly (see board/SPEC.md qemu contract). Just refresh the
# initramfs and print the run command.
qemu_image() {
	zimg="$out/zImage"
	[ -f "$zimg" ] || { echo "mkimage.sh: no $zimg (run toolchain/build-kernel.sh)" >&2; return 1; }
	"$here/mkinitramfs.sh" || return 1
	cmdline="$(sed -n 's/^  cmdline: *"\([^"]*\)".*/\1/p' "$device" | head -n1)"
	mem="$(sed -n 's/^CONFIG_BL_BOARD_QEMU_MEM="\(.*\)"/\1/p' "$config" 2>/dev/null | head -n1)"
	cpu="$(sed -n 's/^CONFIG_BL_BOARD_QEMU_CPU="\(.*\)"/\1/p' "$config" 2>/dev/null | head -n1)"
	[ -n "$mem" ] || mem=128
	cpuarg=""; [ -n "$cpu" ] && cpuarg="-cpu $cpu"
	echo "-- qemu ready: $out/zImage + $out/initramfs.cpio.gz"
	echo "-- run: qemu-system-arm -M versatilepb $cpuarg -m $mem -kernel $out/zImage -initrd $out/initramfs.cpio.gz -sd $out/full.img -append \"$cmdline\" -nographic"
}

if [ "$method" = "sd-boot" ]; then
	leo_bootfiles
elif [ "$method" = "qemu" ]; then
	qemu_image
elif [ "$method" = "uboot" ]; then
	uboot_bootimg
elif grep -q '^CONFIG_BL_BOOT_IMG=y' "$config"; then
	# Any trout kernel ref uses the trout header contract (header donor
	# + cmdline + our initramfs); raw zImage or hand-written headers hang
	# on the SPL. Non-trout boards keep the empty stub below.
	case "$kernel_ref" in
	trout-*) trout_bootimg ;;
	*)
		echo "-- boot.img -> $out/boot.img (stub: mkbootimg zImage+initramfs)"
		: > "$out/boot.img" ;;
	esac
fi
if grep -q '^CONFIG_BL_SD_IMG=y' "$config"; then
	# Full SD image (p1 FAT32 / p2 ext3 / p3 ext3 rootfs). Needs root
	# for loop/mount; override size with SD_SIZE_MB=.
	"$here/mk-sd.sh" --img "$out/full.img"
fi
if grep -q '^CONFIG_BL_REPRODUCIBLE=y' "$config"; then
	(cd "$out" && sha256sum boot.img full.img pkglist.txt 2>/dev/null \
		|| sha256sum bootfiles/zImage bootfiles/initramfs.cpio.gz bootfiles/startup.txt full.img pkglist.txt 2>/dev/null \
		|| sha256sum zImage initramfs.cpio.gz full.img pkglist.txt 2>/dev/null \
		|| sha256sum boot.img pkglist.txt) > "$out/SHA256SUMS" 2>/dev/null || true
	echo "-- wrote $out/SHA256SUMS"
fi
echo OK
