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
#   buildctl install <board>[/variant] [--clean] <mnt> extract rootfs.tar.gz to mounted p3
#   buildctl boot <board>[/variant]                   fastboot boot the boot.img (RAM-boot, never flash)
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
	[ $# -ge 2 ] || die "usage: buildctl install <board>[/variant] [--clean] <mountpoint>"
	parse_spec "$1"; shift
	clean=0
	[ "${1:-}" = "--clean" ] && { clean=1; shift; }
	mnt="$1"
	[ -d "$mnt" ] || die "$mnt is not a directory (mount p3 first)"
	[ -f "$OUT/rootfs.tar.gz" ] || die "no $OUT/rootfs.tar.gz (build first)"
	if [ "$clean" -eq 1 ]; then
		echo "buildctl: emptying $mnt (keeping lost+found)"
		find "$mnt" -mindepth 1 -maxdepth 1 ! -name 'lost+found' -exec rm -rf {} +
	fi
	tar -xzpf "$OUT/rootfs.tar.gz" -C "$mnt" --strip-components=1 --overwrite
	sync
	echo "buildctl: installed $OUT/rootfs.tar.gz -> $mnt"
}

cmd_boot() {
	[ $# -eq 1 ] || die "usage: buildctl boot <board>[/variant]"
	parse_spec "$1"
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
