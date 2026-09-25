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
#   buildctl init [--full]                            fetch toolchain + binary files, verify setup
#     default: kernel trees, AOSP prebuilt, sha-pinned images; report blobs
#     --full: also build the musl cross toolchain (hours)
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

# ---- init: first-time setup (stub) ----
# Pulls everything `build` needs that is not in git: kernel trees,
# the AOSP kernel toolchain, and sha-pinned prebuilt images; checks
# the musl cross (built only with --full). Extract-only blobs in
# bin/ are reported, never downloaded.
init_have() { command -v "$1" >/dev/null 2>&1; }

init_dl() { # <url> <dest>: curl preferred, wget fallback
	if init_have curl; then curl -fsSL -o "$2" "$1"; else wget -q -O "$2" "$1"; fi
}

# verify one sha-pinned file; fetch from origin (file URL or dir) if missing/bad
init_pinned() { # <relpath> <sha256> <origin>
	irel="$1"; iwant="$2"; iorg="$3"
	if [ -f "$ROOT/$irel" ]; then
		igot="$(sha256sum "$ROOT/$irel" | awk '{print $1}')"
		if [ "$igot" = "$iwant" ]; then echo "buildctl: ok $irel"; return 0; fi
		echo "buildctl: SHA256 mismatch $irel (have $igot) — refetching"
	else
		echo "buildctl: missing $irel — fetching"
	fi
	if [ -z "$iorg" ]; then
		echo "buildctl: no origin recorded for $irel (extract from device)" >&2; return 1
	fi
	ibase="$(basename "$irel")"
	itmp="$ROOT/$irel.dl$$"
	mkdir -p "$(dirname "$ROOT/$irel")"
	for iurl in "$iorg" "$iorg/$ibase"; do
		echo "buildctl: trying $iurl"
		if init_dl "$iurl" "$itmp" 2>/dev/null; then
			igot="$(sha256sum "$itmp" | awk '{print $1}')"
			if [ "$igot" = "$iwant" ]; then
				mv "$itmp" "$ROOT/$irel"; echo "buildctl: ok $irel"; return 0
			fi
			echo "buildctl: bad sha256 from $iurl" >&2
		fi
	done
	rm -f "$itmp"
	echo "buildctl: FAILED $irel — fetch by hand from $iorg (want sha256 $iwant)" >&2
	return 1
}

cmd_init() {
	full=0
	while [ $# -gt 0 ]; do
		case "$1" in
			--full) full=1; shift ;;
			*) die "usage: buildctl init [--full]" ;;
		esac
	done
	echo "== buildctl init =="
	# 1. host tools
	miss=""
	for t in git make awk patch perl tar sha256sum; do
		init_have "$t" || miss="$miss $t"
	done
	if init_have curl || init_have wget; then :; else miss="$miss curl-or-wget"; fi
	if init_have cc || init_have gcc; then :; else miss="$miss cc/gcc"; fi
	[ -z "$miss" ] || die "missing host tools:$miss"
	echo "buildctl: host tools ok"
	# 2. kernel trees + AOSP prebuilt kernel toolchain.
	# Guarded: one bad repo must not abort the whole setup — the
	# verification steps below report exactly what is still missing.
	rc=0
	sh "$ROOT/toolchain/fetch.sh" || { echo "buildctl: fetch.sh FAILED (see above) — continuing" >&2; rc=1; }
	# 3. sha-pinned prebuilt images (kind: prebuilt in kernel-refs.yml).
	# NOTE: via tempfile, not a pipe — `rc=1` inside a pipeline would
	# die in a subshell and never reach the parent (POSIX sh, no lastpipe).
	prelist="${TMPDIR:-/tmp}/buildctl-init-$$.list"
	awk '
		function emit() { if (kind == "prebuilt") print img "|" isha "|" mod "|" msha "|" org }
		/^  - id: / { emit(); kind=""; img=""; isha=""; mod=""; msha=""; org="" }
		/^    kind: / { kind=$2 }
		/^    image: / { img=$2 }
		/^    image_sha256: / { isha=$2 }
		/^    modules: / { mod=$2 }
		/^    modules_sha256: / { msha=$2 }
		/^    origin: / { org=$2 }
		END { emit() }
	' "$ROOT/toolchain/kernel-refs.yml" > "$prelist"
	while IFS='|' read -r img isha mod msha org; do
		[ -n "$img" ] || continue
		init_pinned "$img" "$isha" "$org" || rc=1
		if [ -n "$mod" ]; then init_pinned "$mod" "$msha" "$org" || rc=1; fi
	done < "$prelist"
	rm -f "$prelist"
	# 4. musl cross (hours to build — only with --full)
	musl="$ROOT/toolchain/prefix/gcc-4.9-musl-armv5te/bin/arm-linux-musleabi-gcc"
	if [ -x "$musl" ]; then
		echo "buildctl: ok musl cross ($("$musl" -dumpversion 2>/dev/null || echo version-unknown))"
	elif [ "$full" -eq 1 ]; then
		sh "$ROOT/toolchain/build-toolchain.sh"
	else
		echo "buildctl: musl cross MISSING (toolchain/prefix/gcc-4.9-musl-armv5te)" >&2
		echo "buildctl: run 'buildctl init --full' to build it (hours), or install" >&2
		echo "buildctl: a musl-cross-make tree there — see toolchain/toolchains.yml" >&2
		rc=1
	fi
	# 5. extract-only blobs: report, never download
	for b in "$ROOT"/bin/*/*/BLOB.yml; do
		[ -f "$b" ] || continue
		echo "buildctl: blob $(sed -n 's/^name: //p' "$b" | head -n1) extract-only (see ${b#$ROOT/})"
	done
	# 6. env smoke test per arch tier
	for a in armv4t armv5te armv6; do
		if sh "$ROOT/toolchain/env.sh" --arch "$a" >/dev/null 2>&1; then
			echo "buildctl: env $a ok"
		else
			echo "buildctl: env $a incomplete (toolchain missing?)" >&2
		fi
	done
	if [ "$rc" -eq 0 ]; then echo "buildctl: init complete"; else die "init incomplete (see above)"; fi
}

cmd="${1:-help}"; shift || true
case "$cmd" in
	boards) cmd_boards "$@" ;;
	build) cmd_build "$@" ;;
	install) cmd_install "$@" ;;
	boot) cmd_boot "$@" ;;
	ssh) cmd_ssh "$@" ;;
	serve) cmd_serve "$@" ;;
	init) cmd_init "$@" ;;
	help|--help|-h) sed -n '2,18p' "$0" ;;
	*) die "unknown command: $cmd (try: buildctl help)" ;;
esac
EOF
chmod +x "$root/buildctl"
echo "buildctl ok"
