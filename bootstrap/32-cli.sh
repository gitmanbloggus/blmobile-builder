#!/bin/sh
# bootstrap/32-cli.sh — buildctl: the one frontend for everything.
# Usage: sh bootstrap/32-cli.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"

cat > "$root/buildctl" <<'EOF'
#!/bin/sh
# buildctl — the blmobile frontend. Replaces bare make invocations.
# Usage:
#   buildctl boards                                   list boards + variants
#   buildctl build <board>[/variant] [steps...]       build (default: rootfs image)
#     steps: toolchain kernel packages rootfs image all
#     default steps (fast): defconfig rootfs image
#     'all' = toolchain kernel packages rootfs image (hours)
#   buildctl install <board>[/variant] [--clean] [--fat <p1dir>] <mnt>  extract rootfs.tar.gz to mounted p3
#     (--fat: sd-boot boards also copy bootfiles/ to the mounted p1 FAT32)
#   buildctl boot <board>[/variant]                   boot it: fastboot boot (trout), qemu-system-arm (qemu)
#   buildctl ssh <board>                              ssh to the board over usb0
#   buildctl serve [port]                             serve packages/repo over HTTP (for on-device bpm)
#
# Variant is part of the spec (htc-dream/fluxbox) and travels with every
# sub-command — no more bare `make rootfs` clobbering the wrong out/ dir.
set -eu

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILDER="$ROOT/builder"

die() { echo "buildctl: $*" >&2; exit 1; }

# split <board>[/variant] into BOARD VARIANT (globals)
parse_spec() {
	case "$1" in
		*/*) BOARD="${1%%/*}"; VARIANT="${1#*/}" ;;
		*) BOARD="$1"; VARIANT="" ;;
	esac
	[ -f "$ROOT/board/$BOARD/device.yml" ] || die "no board/$BOARD/device.yml (try: buildctl boards)"
	if [ -n "$VARIANT" ]; then
		[ -f "$BUILDER/configs/$BOARD-$VARIANT"_defconfig ] \
			|| die "no configs/$BOARD-$VARIANT"_defconfig
	fi
	export BOARD VARIANT
	OUT="$ROOT/out/$BOARD${VARIANT:+-$VARIANT}"
	export OUT
}

board_arch() { sed -n 's/^arch: //p' "$ROOT/board/$BOARD/device.yml" | head -n1; }

do_defconfig() {
	[ -n "$VARIANT" ] \
		&& make -C "$BUILDER" defconfig BOARD="$BOARD" VARIANT="$VARIANT" \
		|| make -C "$BUILDER" defconfig BOARD="$BOARD"
}

# variants share the board kernel: copy zImage+modinst when missing.
share_kernel() {
	[ -n "$VARIANT" ] || return 0
	if [ ! -f "$OUT/zImage" ] && [ -f "$ROOT/out/$BOARD/zImage" ]; then
		echo "buildctl: sharing $BOARD kernel with $BOARD/$VARIANT"
		cp "$ROOT/out/$BOARD/zImage" "$OUT/"
		[ -d "$ROOT/out/$BOARD/modinst" ] && cp -r "$ROOT/out/$BOARD/modinst" "$OUT/" || true
	fi
}

cmd_boards() {
	for d in "$ROOT"/board/*/; do
		b="$(basename "$d")"
		[ -f "$d/device.yml" ] || continue
		vars="$(ls "$BUILDER/configs/$b-"*_defconfig 2>/dev/null | sed "s/.*$b-//;s/_defconfig//" | tr '\n' ' ')"
		echo "$b${vars:+  variants: $vars}"
	done
}

cmd_build() {
	[ $# -ge 1 ] || die "usage: buildctl build <board>[/variant] [steps...]"
	parse_spec "$1"; shift
	steps="${*:-rootfs image}"
	case " $steps " in *" all "*) steps="toolchain kernel packages rootfs image" ;; esac

	do_defconfig
	for s in $steps; do
		case "$s" in
			toolchain)
				sh "$ROOT/toolchain/build-toolchain.sh" ;;
			kernel)
				eval "$(sh "$ROOT/toolchain/env.sh" --arch "$(board_arch)" --board "$BOARD")"
				sh "$ROOT/toolchain/build-kernel.sh" --board "$BOARD" ;;
			packages)
				pkgs="$(sed -n 's/^CONFIG_BL_PKG_\([A-Z0-9_]*\)=y/\1/p' "$BUILDER/.config" | tr 'A-Z_' 'a-z-' | tr '\n' ' ')"
				sh "$ROOT/packages/build.sh" --arch "$(board_arch)" $pkgs ;;
			rootfs)
				share_kernel
				make -C "$BUILDER" rootfs BOARD="$BOARD" ${VARIANT:+VARIANT="$VARIANT"} ;;
			image)
				share_kernel
				make -C "$BUILDER" image BOARD="$BOARD" ${VARIANT:+VARIANT="$VARIANT"} ;;
			*) die "unknown step: $s" ;;
		esac
	done
	echo "buildctl: done -> $OUT"
}

cmd_install() {
	[ $# -ge 2 ] || die "usage: buildctl install <board>[/variant] [--clean] [--fat <p1dir>] <mountpoint>"
	parse_spec "$1"; shift
	clean=0; fat=""
	while [ $# -gt 0 ]; do
		case "$1" in
			--clean) clean=1; shift ;;
			--fat) fat="$2"; shift 2 ;;
			-*) die "usage: buildctl install <board>[/variant] [--clean] [--fat <p1dir>] <mountpoint>" ;;
			*) break ;;
		esac
	done
	mnt="${1:?usage: buildctl install <board>[/variant] [--clean] [--fat <p1dir>] <mountpoint>}"
	[ -d "$mnt" ] || die "$mnt is not a directory (mount p3 first)"
	[ -f "$OUT/rootfs.tar.gz" ] || die "no $OUT/rootfs.tar.gz (build first)"
	if [ "$clean" -eq 1 ]; then
		echo "buildctl: emptying $mnt (keeping lost+found)"
		find "$mnt" -mindepth 1 -maxdepth 1 ! -name 'lost+found' -exec rm -rf {} +
	fi
	tar -xzpf "$OUT/rootfs.tar.gz" -C "$mnt" --strip-components=1 --overwrite
	sync
	echo "buildctl: installed $OUT/rootfs.tar.gz -> $mnt"
	# sd-boot (HaRET): bootfiles go to the p1 FAT32 root, next to haret.exe.
	if [ -n "$fat" ]; then
		[ -d "$fat" ] || die "$fat is not a directory (mount p1 first)"
		[ -d "$OUT/bootfiles" ] || die "no $OUT/bootfiles (build image first)"
		cp "$OUT/bootfiles"/zImage "$OUT/bootfiles"/initramfs.cpio.gz "$OUT/bootfiles"/startup.txt "$fat/"
		sync
		echo "buildctl: installed $OUT/bootfiles/ -> $fat"
	fi
}

cmd_boot() {
	[ $# -eq 1 ] || die "usage: buildctl boot <board>[/variant]"
	parse_spec "$1"
	method="$(sed -n 's/^  method: //p' "$ROOT/board/$BOARD/device.yml" | head -n1)"
	if [ "$method" = "sd-boot" ]; then
		die "$BOARD is sd-boot (HaRET): copy $OUT/bootfiles/ to the SD p1 FAT32 root and run haret.exe — no fastboot boot"
	fi
	if [ "$method" = "qemu" ]; then
		command -v qemu-system-arm >/dev/null || die "qemu-system-arm not found"
		[ -f "$OUT/zImage" ] || die "no $OUT/zImage (build image first)"
		[ -f "$OUT/initramfs.cpio.gz" ] || die "no $OUT/initramfs.cpio.gz (build image first)"
		cmdline="$(sed -n 's/^  cmdline: *"\([^"]*\)".*/\1/p' "$ROOT/board/$BOARD/device.yml" | head -n1)"
		cfg="$BUILDER/.config"
		mem="$(sed -n 's/^CONFIG_BL_BOARD_QEMU_MEM="\(.*\)"/\1/p' "$cfg" 2>/dev/null | head -n1)"
		extra="$(sed -n 's/^CONFIG_BL_BOARD_QEMU_EXTRA_ARGS="\(.*\)"/\1/p' "$cfg" 2>/dev/null | head -n1)"
		[ -n "$mem" ] || mem=128
		# shellcheck disable=SC2086
		echo "buildctl: booting $OUT in qemu-system-arm (Ctrl-A X to quit)"
		if [ -f "$OUT/full.img" ]; then
			exec qemu-system-arm -M versatilepb -m "$mem" -kernel "$OUT/zImage" \
				-initrd "$OUT/initramfs.cpio.gz" -sd "$OUT/full.img" \
				-append "$cmdline" -nographic $extra
		else
			echo "buildctl: note: no $OUT/full.img (SD_IMG off?) — root mounts will fail, initramfs shell only" >&2
			exec qemu-system-arm -M versatilepb -m "$mem" -kernel "$OUT/zImage" \
				-initrd "$OUT/initramfs.cpio.gz" \
				-append "$cmdline" -nographic $extra
		fi
	fi
	[ -f "$OUT/boot.img" ] || die "no $OUT/boot.img (build first)"
	command -v fastboot >/dev/null || die "fastboot not found"
	echo "buildctl: RAM-booting $OUT/boot.img (never flashing)"
	fastboot boot "$OUT/boot.img"
}

cmd_ssh() {
	[ $# -eq 1 ] || die "usage: buildctl ssh <board>"
	parse_spec "$1"
	# per-board SSH endpoints (usb0 gadget conventions)
	case "$BOARD" in
		htc-dream) exec ssh -o HostKeyAlgorithms=+ssh-rsa root@192.168.0.202 "$@" ;;
		htc-hd2) exec ssh -o HostKeyAlgorithms=+ssh-rsa root@192.168.0.203 "$@" ;;
		*) die "no SSH endpoint known for $BOARD" ;;
	esac
}

cmd_serve() {
	port="${1:-8000}"
	[ -d "$ROOT/packages/repo" ] || die "no packages/repo (build packages first)"
	echo "buildctl: serving $ROOT/packages/repo on :$port (device repo: http://192.168.0.200:$port)"
	exec python3 -m http.server "$port" -d "$ROOT/packages/repo"
}

cmd="${1:-help}"; shift || true
case "$cmd" in
	boards) cmd_boards "$@" ;;
	build) cmd_build "$@" ;;
	install) cmd_install "$@" ;;
	boot) cmd_boot "$@" ;;
	ssh) cmd_ssh "$@" ;;
	serve) cmd_serve "$@" ;;
	help|--help|-h) sed -n '2,15p' "$0" ;;
	*) die "unknown command: $cmd (try: buildctl help)" ;;
esac
EOF
chmod +x "$root/buildctl"
echo "buildctl ok"
