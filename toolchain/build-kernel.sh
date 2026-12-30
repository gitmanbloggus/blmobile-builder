#!/bin/sh
# toolchain/build-kernel.sh — build zImage + modules for a board. POSIX sh.
# Usage: build-kernel.sh --board <codename> [--jobs N] [--out out/<board>] [--ref <id>]
#   --ref overrides device.yml's kernel ref (variants with their own kernel)
# Reads board/<b>/device.yml (kernel ref/defconfig/fragment), applies
# toolchain/configs fragment + drv/*/ patches scoped to the board.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"

board=""; jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"; out=""; refarg=""
while [ $# -gt 0 ]; do
	case "$1" in
		--board) board="$2"; shift 2 ;;
		--jobs) jobs="$2"; shift 2 ;;
		--out) out="$2"; shift 2 ;;
		--ref) refarg="$2"; shift 2 ;;
		*) echo "usage: build-kernel.sh --board <codename> [--jobs N] [--out DIR] [--ref ID]" >&2; exit 1 ;;
	esac
done
[ -n "$board" ] || { echo "usage: build-kernel.sh --board <codename>" >&2; exit 1; }

dev="$root/board/$board/device.yml"
[ -f "$dev" ] || { echo "build-kernel.sh: $dev not found" >&2; exit 1; }

kref="$(sed -n 's/^  ref: //p' "$dev" | head -n1)"
defc="$(sed -n 's/^  defconfig: //p' "$dev" | head -n1)"
frag="$(sed -n 's/^  fragment: //p' "$dev" | head -n1)"
[ -n "$refarg" ] && kref="$refarg"
[ -n "$kref" ] || { echo "build-kernel.sh: kernel ref missing in $dev" >&2; exit 1; }
[ -n "$out" ] || out="$root/out/$board"

# ref entry accessor (flat keys inside the kref paragraph of kernel-refs.yml)
refget() { # <key> -> value
	awk -v id="$kref" -v k="$1" '
		/^  - id: / { cur=$3 }
		cur == id && index($0, "    " k ": ") == 1 { print substr($0, length(k) + 7); exit }
	' "$root/toolchain/kernel-refs.yml"
}
# fragment may live on the ref entry (device.yml key wins when present).
if [ -z "$frag" ]; then
	frag="$(refget fragment)"
	[ -n "$frag" ] && echo "-- fragment from ref: $frag"
fi

# Prebuilt kernel images (kind: prebuilt): no source tree, no
# compilation, no drv patches. SHA-verify the vendored files, stage
# zImage + modinst, record provenance, done.
if [ "$(refget kind)" = "prebuilt" ]; then
	img="$(refget image)"; isha="$(refget image_sha256)"
	mod="$(refget modules)"; msha="$(refget modules_sha256)"
	[ -n "$img" ] && [ -n "$isha" ] && [ -n "$mod" ] && [ -n "$msha" ] \
		|| { echo "build-kernel.sh: $kref prebuilt entry needs image(_sha256) + modules(_sha256)" >&2; exit 1; }
	[ -f "$root/$img" ] || { echo "build-kernel.sh: $img not found" >&2; exit 1; }
	[ -f "$root/$mod" ] || { echo "build-kernel.sh: $mod not found" >&2; exit 1; }
	got="$(sha256sum "$root/$img" | awk '{print $1}')"
	[ "$got" = "$isha" ] || { echo "build-kernel.sh: SHA256 MISMATCH $img" >&2; exit 1; }
	got="$(sha256sum "$root/$mod" | awk '{print $1}')"
	[ "$got" = "$msha" ] || { echo "build-kernel.sh: SHA256 MISMATCH $mod" >&2; exit 1; }
	echo "== kernel: board=$board ref=$kref (prebuilt) =="
	mkdir -p "$out"
	cp "$root/$img" "$out/zImage"
	rm -rf "$out/modinst"; mkdir -p "$out/modinst"
	tar -xjf "$root/$mod" -C "$out/modinst"
	# prune builder-machine symlinks (dangling here); keep the payload.
	rm -f "$out/modinst"/lib/modules/*/source "$out/modinst"/lib/modules/*/build
	{ echo "ref: $kref"; echo "image: $img $isha"; echo "modules: $mod $msha"; } > "$out/kernel.provenance"
	echo "zImage -> $out/zImage"
	echo "modules -> $out/modinst"
	exit 0
fi

# Local kernel trees (kind: local): another checkout with its own build
# script (e.g. the mainline Dream port). Run it, then stage its zImage
# (DTB appended), its installed modules and the files it wants in the
# initramfs (out/initramfs-extra/, picked up by mkinitramfs.sh).
if [ "$(refget kind)" = "local" ]; then
	ldir="${DREAM_MAINLINE:-$root/$(refget dir)}"
	[ -d "$ldir" ] || { echo "build-kernel.sh: no local tree $ldir (set DREAM_MAINLINE=)" >&2; exit 1; }
	ldir="$(cd "$ldir" && pwd)"
	echo "== kernel: board=$board ref=$kref (local: $ldir) =="
	b="$(refget build)"
	# A clean environment: the tree picks its own compiler and paths, and
	# buildctl's exports (OUT, BOARD, env.sh's older CROSS_COMPILE...) would
	# redirect it.
	[ -z "$b" ] || [ -n "${NO_KERNEL_BUILD:-}" ] ||
		env -i PATH="$PATH" HOME="$HOME" sh "$ldir/$b" || exit 1
	img="$ldir/$(refget image)"; mroot="$ldir/$(refget modules_root)"
	[ -f "$img" ] || { echo "build-kernel.sh: no $img" >&2; exit 1; }
	[ -d "$mroot/lib/modules" ] || { echo "build-kernel.sh: no $mroot/lib/modules" >&2; exit 1; }
	mkdir -p "$out"
	cp "$img" "$out/zImage"
	rm -rf "$out/modinst" "$out/initramfs-extra"; mkdir -p "$out/modinst/lib" "$out/initramfs-extra"
	cp -a "$mroot/lib/modules" "$out/modinst/lib/"
	for f in $(refget initramfs_extra); do
		[ -f "$mroot/$f" ] || { echo "build-kernel.sh: no $mroot/$f" >&2; exit 1; }
		mkdir -p "$out/initramfs-extra/$(dirname "$f")"
		cp -a "$mroot/$f" "$out/initramfs-extra/$f"
	done
	{ echo "ref: $kref"; echo "local: $ldir"
	  (cd "$ldir" && git -C linux-mainline describe --always --dirty 2>/dev/null | sed 's/^/tree: /') || true
	  echo "image: $(sha256sum "$out/zImage" | awk '{print $1}')"; } > "$out/kernel.provenance"
	echo "zImage -> $out/zImage"
	echo "modules -> $out/modinst"
	echo "initramfs extras -> $out/initramfs-extra"
	exit 0
fi

[ -n "$defc" ] || { echo "build-kernel.sh: kernel defconfig missing in $dev" >&2; exit 1; }

eval "$(sh "$here/env.sh" --arch "$(sed -n 's/^arch: //p' "$dev" | head -n1)" --board "$board")"
src="${KERNEL_SRC:-$root/toolchain/src/$kref}"
[ -d "$src" ] || { echo "build-kernel.sh: no tree at $src (run toolchain/fetch.sh --ref $kref)" >&2; exit 1; }
command -v "${KERNEL_CROSS}gcc" >/dev/null 2>&1 || { echo "build-kernel.sh: no ${KERNEL_CROSS}gcc" >&2; exit 1; }

# Host-compat: 2.6 timeconst.pl uses defined(@array), rejected by Perl
# >= 5.22. HOST-only script (identical output) — safe to patch the tree.
# Provenance: full-lenny-on-dream kernel/patches/timeconst-perl522.patch.
if grep -q 'if (!defined(@val))' "$src/kernel/timeconst.pl" 2>/dev/null; then
	echo "-- host patch: timeconst.pl (Perl >= 5.22)"
	patch -d "$src" -p1 --forward < "$root/toolchain/patches/timeconst-perl522.patch" || exit 1
fi

# kconfig-set helper (same semantics as full-lenny 41-kconfig-set.sh)
kset() {
	cfg="$1"; key="$2"; val="$3"
	tmp="$cfg.new"
	awk -v k="$key" -v v="$val" '
		$0 == k "=y" || $0 == k "=m" || $0 ~ "^" k "=" || $0 == "# " k " is not set" { skip=1; next }
		{ print }
		END {
			if (v == "n") print "# " k " is not set"
			else if (v ~ /^".*"$/) print k "=" v
			else print k "=" v
		}
	' "$cfg" > "$tmp" && mv "$tmp" "$cfg"
}

echo "== kernel: board=$board ref=$kref base=$defc =="
make -C "$src" ARCH=arm CROSS_COMPILE="$KERNEL_CROSS" "$defc" >/dev/null

# fragment: =y/=m lines enable, '# X is not set' disables, KEY="str" sets
if [ -n "$frag" ] && [ -f "$root/$frag" ]; then
	echo "-- fragment: $frag"
	while IFS= read -r line; do
		case "$line" in \#*|"") continue ;; esac
		case "$line" in
			CONFIG_*=y|CONFIG_*=m|CONFIG_*=0x*|CONFIG_*=[0-9]*) kset "$src/.config" "${line%%=*}" "${line#*=}" ;;
			CONFIG_*='"'*'"')      kset "$src/.config" "${line%%=*}" "${line#*=}" ;;
		esac
	done < "$root/$frag"
	grep -E '^# CONFIG_.* is not set' "$root/$frag" \
		| sed -E 's/^# (CONFIG_[A-Za-z0-9_]+) is not set/\1/' \
		| while read -r key; do [ -n "$key" ] && kset "$src/.config" "$key" n || true; done || true
fi

# drv patches scoped to this board (boards: ["*"] or [board, ...]) and
# kernel version (kernels: [2.6.29] etc; empty/missing = all versions).
# Idempotent: skip patches already applied (verified via reverse dry-run).
kver="$(awk '/^VERSION =/ {v=$3} /^PATCHLEVEL =/ {p=$3} /^SUBLEVEL =/ {s=$3} END {print v"."p"."s}' "$src/Makefile")"
for d in "$root"/drv/*/*/DRV.yml; do
	[ -f "$d" ] || continue
	boards="$(sed -n 's/^boards: //p' "$d" | head -n1)"
	case "$boards" in
		*'"*"'*|*"$board"*) : ;;
		*) continue ;;
	esac
	kerns="$(sed -n 's/^kernels: //p' "$d" | head -n1)"
	case "$kerns" in
		""|*"*"*) : ;;
		*"$kver"*) : ;;
		*) echo "-- skip $d (kernels $kerns vs tree $kver)"; continue ;;
	esac
	ddir="$(dirname "$d")"
	for p in "$ddir"/patches/*.patch; do
		[ -f "$p" ] || continue
		if patch -d "$src" -p1 -N --dry-run < "$p" >/dev/null 2>&1; then
			echo "-- patch: $d : $(basename "$p")"
			patch -d "$src" -p1 -N < "$p" || { echo "PATCH FAILED: $p" >&2; exit 1; }
		elif patch -d "$src" -p1 -R --dry-run < "$p" >/dev/null 2>&1; then
			echo "-- skipped (already applied): $(basename "$p")"
		else
			echo "PATCH FAILED: $p" >&2; exit 1
		fi
	done
done

yes "" | make -C "$src" ARCH=arm CROSS_COMPILE="$KERNEL_CROSS" oldconfig >/dev/null
make -C "$src" ARCH=arm CROSS_COMPILE="$KERNEL_CROSS" -j"$jobs" zImage modules

mkdir -p "$out"
cp "$src/arch/arm/boot/zImage" "$out/zImage"
cp "$src/.config" "$out/kernel.config"
echo "zImage -> $out/zImage"
# Modules land in out/<board>/modinst (mkrootfs.sh stages + indexes them).
# Always refreshed: stale modules against a new kernel are worse than none.
# Absolute path: make -C changes directory, relative INSTALL_MOD_PATH
# would install into the kernel tree.
rm -rf "$out/modinst"
make -C "$src" ARCH=arm CROSS_COMPILE="$KERNEL_CROSS" \
	INSTALL_MOD_PATH="$(cd "$root" && pwd)/out/$board/modinst" modules_install >/dev/null
echo "modules -> $out/modinst"
