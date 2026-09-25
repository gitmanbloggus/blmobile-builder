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
#   buildctl install-boot <board>[/variant] [target]  install boot payload on its target
#     fastboot: flash boot.img (needs --force); sd-boot: copy bootfiles/ to mounted p1; nand-boot: --dfu|--mtd
#   buildctl boot <board>[/variant]                   boot it: fastboot boot (trout), qemu-system-arm (qemu)
#   buildctl ssh <board>                              ssh to the board over usb0
#   buildctl push <board> [--to DIR] FILE...        scp files to the board (port of Lenny 60)
#   buildctl serve [port]                             serve packages/repo over HTTP (for on-device bpm)
#   buildctl enable-internet [--iface IF] [--no-nat]  USB link + NAT sharing (host .200, phone .202)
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

cmd_install_boot() {
	[ $# -ge 1 ] || die "usage: buildctl install-boot <board>[/variant] [target] [--force] [--partition NAME] [--clean] [--dfu [--alt NAME]] [--mtd MTDDEV]"
	parse_spec "$1"; shift
	method="$(sed -n 's/^  method: //p' "$ROOT/board/$BOARD/device.yml" | head -n1)"
	force=0; part="boot"; clean=0; dfu=0; alt="kernel"; mtd=""; target=""
	while [ $# -gt 0 ]; do
		case "$1" in
			--force|--yes|-y) force=1; shift ;;
			--partition) part="$2"; shift 2 ;;
			--clean) clean=1; shift ;;
			--dfu) dfu=1; shift ;;
			--alt) alt="$2"; shift 2 ;;
			--mtd) mtd="$2"; shift 2 ;;
			-h|--help)
				echo "usage: buildctl install-boot <board>[/variant] [target] [options]"
				echo "  fastboot (e.g. htc-dream): install-boot <board> [--partition boot] --force"
				echo "    flashes \$OUT/boot.img via 'fastboot flash'. Without --force: dry check only."
				echo "    RAM-boot (safe) stays under: buildctl boot $BOARD"
				echo "  sd-boot (e.g. htc-hd2):    install-boot <board> [--clean] <p1dir>"
				echo "    copies \$OUT/bootfiles/{zImage,initramfs.cpio.gz,startup.txt} to the mounted p1 FAT32 dir."
				echo "  nand-boot (e.g. openmoko-neo): install-boot <board> (--dfu [--alt NAME] | --mtd MTDDEV) --force"
				echo "    --dfu runs 'dfu-util -a NAME -D \$OUT/boot.img'; --mtd runs 'flash_erase + nandwrite'."
				echo "  qemu: nothing to install (use: buildctl boot $BOARD)"
				return 0 ;;
			-*) die "unknown option: $1 (try: buildctl install-boot $BOARD --help)" ;;
			*) [ -z "$target" ] || die "too many targets: $target $1"; target="$1"; shift ;;
		esac
	done
	case "$method" in
		fastboot)
			[ -z "$target" ] || die "fastboot takes no target (device is on USB) — use: buildctl install-boot $BOARD [--partition $part] --force"
			[ -f "$OUT/boot.img" ] || die "no $OUT/boot.img (build image first)"
			[ -s "$OUT/boot.img" ] || die "$OUT/boot.img is empty (stub — build a real image first)"
			command -v fastboot >/dev/null || die "fastboot not found"
			if [ "$force" -ne 1 ]; then
				echo "buildctl: $OUT/boot.img ready ($(stat -c%s "$OUT/boot.img") bytes) — NOT flashing without --force" >&2
				echo "buildctl: safe RAM-boot: buildctl boot $BOARD" >&2
				echo "buildctl: to flash: buildctl install-boot $BOARD --force [--partition $part]" >&2
				echo "buildctl: WARNING: trout is S-ON for bring-up — flashing can brick; prefer 'buildctl boot'" >&2
				return 1
			fi
			if ! fastboot devices 2>/dev/null | grep -q .; then
				die "no fastboot device visible (boot the SPL to fastboot mode, check USB)"
			fi
			echo "buildctl: flashing $OUT/boot.img -> $part (fastboot flash)"
			fastboot flash "$part" "$OUT/boot.img"
			echo "buildctl: flashed $part" ;;
		sd-boot)
			[ -n "$target" ] || die "usage: buildctl install-boot $BOARD [--clean] <p1dir> (mount p1 FAT32 first)"
			[ -d "$target" ] || die "$target is not a directory (mount p1 first)"
			[ -d "$OUT/bootfiles" ] || die "no $OUT/bootfiles (build image first)"
			for bf in zImage initramfs.cpio.gz startup.txt; do
				[ -f "$OUT/bootfiles/$bf" ] || die "no $OUT/bootfiles/$bf"
			done
			if [ "$clean" -eq 1 ]; then
				echo "buildctl: cleaning $target (zImage initramfs.cpio.gz startup.txt)"
				rm -f "$target/zImage" "$target/initramfs.cpio.gz" "$target/startup.txt"
			fi
			cp "$OUT/bootfiles"/zImage "$OUT/bootfiles"/initramfs.cpio.gz "$OUT/bootfiles"/startup.txt "$target/"
			sync
			echo "buildctl: installed $OUT/bootfiles/ -> $target" ;;
		nand-boot)
			[ -f "$OUT/boot.img" ] || die "no $OUT/boot.img (build image first)"
			[ -s "$OUT/boot.img" ] || die "$OUT/boot.img is empty (stub — build a real image first)"
			if [ "$dfu" -eq 1 ] && [ -n "$mtd" ]; then
				die "--dfu and --mtd are exclusive"
			fi
			if [ "$dfu" -eq 1 ]; then
				[ "$force" -eq 1 ] || die "refusing to dfu-flash without --force (would write NAND)"
				command -v dfu-util >/dev/null || die "dfu-util not found"
				echo "buildctl: flashing $OUT/boot.img via dfu-util -a $alt"
				dfu-util -a "$alt" -D "$OUT/boot.img"
				echo "buildctl: dfu-flashed $alt"
			elif [ -n "$mtd" ]; then
				[ "$force" -eq 1 ] || die "refusing to nandwrite without --force (would write $mtd)"
				[ -e "$mtd" ] || die "$mtd not found"
				command -v flash_erase >/dev/null || die "flash_erase (mtd-utils) not found"
				command -v nandwrite >/dev/null || die "nandwrite (mtd-utils) not found"
				echo "buildctl: erasing $mtd"
				flash_erase "$mtd" 0 0
				echo "buildctl: writing $OUT/boot.img -> $mtd"
				nandwrite -p "$mtd" "$OUT/boot.img"
				echo "buildctl: wrote $mtd"
			else
				die "usage: buildctl install-boot $BOARD (--dfu [--alt NAME] | --mtd MTDDEV) --force"
			fi
			[ -z "$target" ] || die "nand-boot takes no <target> positional (use --dfu or --mtd)" ;;
		qemu)
			die "$BOARD is qemu: nothing to install — run: buildctl boot $BOARD" ;;
		*)
			die "$BOARD has unknown boot method '$method' (see board/$BOARD/device.yml)" ;;
	esac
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

# Port of full-lenny scripts/60-push-to-dream.sh (bash -> POSIX sh).
# Pushes files over scp -O (legacy protocol: our dropbear serves the
# scp receiver, no SFTP subsystem on device). Modern crypto suffices
# (dropbear 2024 + ed25519 host key); password prompts when keyless.
cmd_push() {
	[ $# -ge 2 ] || die "usage: buildctl push <board> [--host IP] [--user U] [--to DIR] [--key PATH] FILE..."
	parse_spec "$1"; shift
	host="192.168.0.202"; user="root"; dest="/root"; key="${DREAM_SSH_KEY:-$HOME/.ssh/id_rsa}"
	files=""
	while [ $# -gt 0 ]; do
		case "$1" in
			--host) host="$2"; shift 2 ;;
			--user) user="$2"; shift 2 ;;
			--to) dest="$2"; shift 2 ;;
			--key) key="$2"; shift 2 ;;
			-h|--help) echo "usage: buildctl push <board> [--host IP] [--user U] [--to DIR] [--key PATH] FILE..."; return 0 ;;
			-*) die "unknown option: $1" ;;
			*) files="$files $1"; shift ;;
		esac
	done
	[ -n "$files" ] || die "buildctl push: no files"
	for f in $files; do [ -f "$f" ] || die "no such file: $f"; done
	if ! ping -c1 -W2 "$host" >/dev/null 2>&1; then
		die "$host unreachable (phone: modprobe g_ether, check usb0; host: 192.168.0.200/24)"
	fi
	# shellcheck disable=SC2086
	if [ -f "$key" ]; then
		scp -O -o StrictHostKeyChecking=accept-new -o ConnectTimeout=5 -i "$key" $files "$user@$host:$dest"
	else
		echo "buildctl: no key at $key, password prompt" >&2
		scp -O -o StrictHostKeyChecking=accept-new -o ConnectTimeout=5 $files "$user@$host:$dest"
	fi
	echo "buildctl: pushed$files to $user@$host:$dest"
}
cmd_serve() {
	port="${1:-8000}"
	[ -d "$ROOT/packages/repo" ] || die "no packages/repo (build packages first)"
	echo "buildctl: serving $ROOT/packages/repo on :$port (device repo: http://192.168.0.200:$port)"
	exec python3 -m http.server "$port" -d "$ROOT/packages/repo"
}

# Port of full-lenny scripts/62-usb-net-connect.sh (bash -> POSIX sh),
# plus the NAT sharing Lenny never had: with --nat (default), the host
# forwards + masquerades so the phone reaches the internet (the device
# side sets default-via-.200 + DNS in 20-usbnet.sh).
cmd_enable_internet() {
	phone="192.168.0.202"; ipaddr="192.168.0.200/24"; iface=""; nat=1
	while [ $# -gt 0 ]; do
		case "$1" in
			--host) phone="$2"; shift 2 ;;
			--ip) ipaddr="$2"; shift 2 ;;
			--iface) iface="$2"; shift 2 ;;
			--no-nat) nat=0; shift ;;
			-h|--help) echo "usage: buildctl enable-internet [--host IP] [--ip CIDR] [--iface IF] [--no-nat]"; return 0 ;;
			*) die "usage: buildctl enable-internet [--host IP] [--ip CIDR] [--iface IF] [--no-nat]" ;;
		esac
	done
	command -v ip >/dev/null || die "host 'ip' tool missing"
	if [ -z "$iface" ]; then
		# candidates: dream0 (udev) first, then USB-looking NICs
		cands=""
		for c in $(ip -o link show | awk -F': ' '{print $2}'); do
			case "$c" in lo|docker*|br-*|virbr*|vnet*|wlp*) continue ;; esac
			case "$c" in dream0) cands="dream0 $cands" ;; enp*|enx*|usb*|eth*) cands="$cands $c" ;; esac
		done
		[ -n "$cands" ] || die "no candidate interfaces (phone plugged in, g_ether loaded?)"
		i=1
		for c in $cands; do
			st="$(ip -o link show "$c" 2>/dev/null | grep -oE 'state [A-Z]+' || echo 'state ?')"
			echo "  [$i] $c ($st)"
			i=$((i + 1))
		done
		printf 'Pick interface: '
		read -r pick || pick=""
		case "$pick" in ''|*[!0-9]*) die "invalid pick" ;; esac
		i=1
		for c in $cands; do
			if [ "$i" -eq "$pick" ]; then iface="$c"; break; fi
			i=$((i + 1))
		done
		[ -n "$iface" ] || die "invalid pick"
	fi
	echo "buildctl: using $iface"
	if command -v nmcli >/dev/null 2>&1; then
		sudo nmcli device set "$iface" managed no 2>/dev/null || true
	fi
	sudo ip addr flush dev "$iface"
	sudo ip addr add "$ipaddr" dev "$iface"
	sudo ip link set "$iface" up
	ip -o -4 addr show "$iface"
	if ! ping -c2 -W2 "$phone" >/dev/null 2>&1; then
		die "no reply from $phone (on phone: modprobe g_ether, check usb0)"
	fi
	echo "buildctl: phone reachable at $phone"
	if [ "$nat" -eq 1 ]; then
		up="$(ip route show default 2>/dev/null | awk '{print $5}' | head -n1)"
		[ -n "$up" ] || die "no default route (no uplink to share)"
		echo "buildctl: sharing $up -> $iface"
		echo 1 | sudo tee /proc/sys/net/ipv4/ip_forward >/dev/null
		sudo iptables -t nat -C POSTROUTING -o "$up" -j MASQUERADE 2>/dev/null \
			|| sudo iptables -t nat -A POSTROUTING -o "$up" -j MASQUERADE
		sudo iptables -C FORWARD -i "$iface" -o "$up" -j ACCEPT 2>/dev/null \
			|| sudo iptables -A FORWARD -i "$iface" -o "$up" -j ACCEPT
		sudo iptables -C FORWARD -i "$up" -o "$iface" -m state --state RELATED,ESTABLISHED -j ACCEPT 2>/dev/null \
			|| sudo iptables -A FORWARD -i "$up" -o "$iface" -m state --state RELATED,ESTABLISHED -j ACCEPT
		echo "buildctl: NAT on. On phone: ping 9.9.9.9"
	fi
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
	install-boot) cmd_install_boot "$@" ;;
	boot) cmd_boot "$@" ;;
	ssh) cmd_ssh "$@" ;;
	serve) cmd_serve "$@" ;;
	enable-internet) cmd_enable_internet "$@" ;;
	push) cmd_push "$@" ;;
	init) cmd_init "$@" ;;
	help|--help|-h) sed -n '2,20p' "$0" ;;
	*) die "unknown command: $cmd (try: buildctl help)" ;;
esac
EOF
chmod +x "$root/buildctl"
echo "buildctl ok"
