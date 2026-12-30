#!/bin/sh
# Assemble the per-board rootfs from .config + board/<codename>/device.yml.
# No compilation here (packages/ + bpm do that). POSIX sh only.
set -eu

here="$(dirname "$0")"
root="$here/.."
config="${KCONFIG_CONFIG:-$here/.config}"

[ -f "$config" ] || { echo "mkrootfs.sh: no $config (run: make -C builder defconfig BOARD=<b>)" >&2; exit 1; }

board="$(sed -n 's/^CONFIG_BL_BOARD="\(.*\)"/\1/p' "$config" | head -n1)"
[ -n "$board" ] || { echo "mkrootfs.sh: CONFIG_BL_BOARD unset" >&2; exit 1; }

device="$root/board/$board/device.yml"
[ -f "$device" ] || { echo "mkrootfs.sh: $device not found (device.yml is authoritative)" >&2; exit 1; }

rootfs_mb="$(sed -n 's/^CONFIG_BL_ROOTFS_MB=\(.*\)/\1/p' "$config" | head -n1)"
echo "== blmobile mkrootfs: board=$board cap=${rootfs_mb:-32}MB =="
echo "-- device : $device"
echo "-- config : $config"

# Package set derived from Kconfig: CONFIG_BL_PKG_<NAME>=y maps to the
# packages/<name>/ recipe (lowercase, _ -> -). Covers present and future
# packages without per-package lines (blobs/drivers use other prefixes).
pkgs="$(sed -n 's/^CONFIG_BL_PKG_\([A-Z0-9_]*\)=y/\1/p' "$config" | tr 'A-Z_' 'a-z-' | tr '\n' ' ')"
echo "-- pkgs   :$pkgs"

# Local bpm repo (packages/build.sh output). bpm maps armv4t/armv5te->arm32l, armv6->arm32.
# Fallback: armv5te userland runs on armv6 CPUs (backward compatible),
# so armv6 boards reuse arm32l until their own toolchain/repo lands.
barch="$(sed -n 's/^arch: //p' "$device" | head -n1)"
case "$barch" in
	armv4t|armv5te) candidates="bpm-arm32l" ;;
	armv6) candidates="bpm-arm32 bpm-arm32l" ;;
	*) candidates="" ;;
esac
repodir=""
for sub in $candidates; do
	if [ -d "$root/packages/repo/$sub" ]; then repodir="$root/packages/repo/$sub"; break; fi
done
if [ -n "$repodir" ]; then
	echo "-- repo   : ${repodir#$root/}/"
else
	echo "-- repo   : none yet (run packages/build.sh --arch $barch vital)" >&2
fi

out="$root/out/$board${VARIANT:+-$VARIANT}"
mkdir -p "$out"

if [ -z "$repodir" ]; then
	echo "mkrootfs.sh: no local repo, cannot assemble rootfs" >&2; exit 1
fi
printf '%s\n' $pkgs > "$out/pkglist.txt"

# Assemble: extract each package data.tar into out/rootfs.
# Missing packages warn + skip (e.g. musl on armv6 boards using the
# arm32l fallback repo — static-only rootfs, no libc needed).
rfs="$out/rootfs"
rm -rf "$rfs"; mkdir -p "$rfs"
for p in $pkgs; do
	dt="$repodir/$p/data.tar"
	if [ ! -f "$dt" ]; then
		echo "-- SKIP $p: not in ${repodir#$root/}/" >&2
		continue
	fi
	tar -xf "$dt" -C "$rfs"
	echo "-- staged $p"
	# bpm entries: record metadata so on-device bpm sees these as
	# installed (removable/upgradable). Mirrors bpm's cache layout:
	# /usr/share/bpm/packages/<name>/{files,version,info,dependencies,installed}
	bpmd="$rfs/usr/share/bpm/packages/$p"
	mkdir -p "$bpmd"
	for mf in files version info dependencies; do
		[ -f "$repodir/$p/$mf" ] && cp "$repodir/$p/$mf" "$bpmd/$mf"
	done
	: > "$bpmd/installed"
done
for d in proc sys dev dev/pts tmp root mnt var/tmp var/lib/xkb etc/rc.local.d root/.ssh var/log; do mkdir -p "$rfs/$d"; done
chmod 1777 "$rfs/tmp" "$rfs/var/tmp"
chmod 700 "$rfs/root/.ssh"

# SSH access: seed root's authorized_keys from the builder's key.
# SSH_PUBKEY=/path/to/id_rsa.pub (default ~/.ssh/id_rsa.pub). Pubkey-only
# auth; root password stays locked. Skipped loudly when no key exists.
pubkey="${SSH_PUBKEY:-$HOME/.ssh/id_rsa.pub}"
if echo " $pkgs " | grep -q " dropbear "; then
	if [ -f "$pubkey" ]; then
		cp "$pubkey" "$rfs/root/.ssh/authorized_keys"
		chmod 600 "$rfs/root/.ssh/authorized_keys"
		echo "-- ssh: root authorized_keys from $pubkey"
	else
		echo "-- ssh: WARNING: no key at $pubkey (SSH_PUBKEY=...); dropbear without authorized_keys" >&2
	fi
fi

# Kernel modules: stage from the kernel build output (out/<board>/modinst,
# produced by toolchain/build-kernel.sh + modules_install) and generate
# modules.dep so modprobe works. Without it, loadable drivers (g_ether)
# can never load at boot.
if [ -d "$out/modinst/lib/modules" ]; then
	mkdir -p "$rfs/lib/modules"
	cp -r "$out/modinst/lib/modules/." "$rfs/lib/modules/"
	for kv in "$rfs"/lib/modules/*/; do
		[ -d "$kv" ] || continue
		rel="$(basename "$kv")"
		# Prefer a real depmod map (keeps inter-module deps: ext4->jbd2).
		# Host depmod is arch-independent (reads ELF, needs no target tools).
		if [ -s "$kv/modules.dep" ]; then
			echo "-- keeping vendored modules.dep for $rel"
		elif command -v depmod >/dev/null 2>&1 \
			&& depmod -b "$rfs" "$rel" 2>/dev/null; then
			echo "-- depmod map for $rel"
		else
			(cd "$kv" && find kernel -name '*.ko' 2>/dev/null | sed 's|$|:|' > modules.dep)
			echo "-- crude modules.dep fallback for $rel"
		fi
		[ -f "$kv/modules.alias" ] || : > "$kv/modules.alias"
		[ -f "$kv/modules.symbols" ] || : > "$kv/modules.symbols"
	done
	echo "-- staged kernel modules + modules.dep"
fi

# Runtime-only rootfs: drop build artifacts the repo keeps for dependents.
# (All target binaries are static or need only libc.so; .so removal is safe
# because no shipped .so exists — verify with: find out/<b>/rootfs -name '*.so*')
rm -rf "$rfs/usr/include" "$rfs/usr/lib/pkgconfig" "$rfs/usr/lib"/*.a \
	"$rfs/usr/share/man" "$rfs/usr/share/doc" "$rfs/usr/share/gtk-doc" \
	"$rfs/usr/share/aclocal"
# Scrub build-tree RPATHs (libtool bakes overlay paths in); missing dirs
# are harmless to the loader, but absolute build paths don't ship.
if command -v patchelf >/dev/null 2>&1; then
	find "$rfs" -type f -perm -u+x | while read -r b; do
		if readelf -d "$b" 2>/dev/null | grep -qE "\(RPATH\)|\(RUNPATH\)"; then
			patchelf --remove-rpath "$b" 2>/dev/null || true
		fi
	done
fi

# Reconcile bpm files lists with the stripped rootfs (dev files above
# are gone from disk; removal must not reference them).
for p in $pkgs; do
	lf="$rfs/usr/share/bpm/packages/$p/files"
	[ -f "$lf" ] || continue
	tmp="$lf.new"
	: > "$tmp"
	while IFS= read -r f; do
		case "$f" in
			./*) [ -f "$rfs/${f#.}" ] && echo "$f" >> "$tmp" ;;
			/*) [ -f "$rfs$f" ] && echo "$f" >> "$tmp" ;;
			*) [ -f "$rfs/$f" ] && echo "$f" >> "$tmp" ;;
		esac
	done < "$lf"
	mv "$tmp" "$lf"
done

# Blobs + drv modules are gated by device.yml devices:/boards: lists (see bin/SPEC.md, drv/SPEC.md).
echo "-- blobs/drivers resolved per device.yml + .config (modules need built kernel)"

# Buildroot-style overlays: board/<board>/overlay/rootfs/ first, then
# extra CONFIG_BL_ROOTFS_OVERLAY directories (space-separated). Relative
# paths come from the repo root; later overlays override earlier ones.
board_ov="$root/board/$board/overlay/rootfs"
if [ -d "$board_ov" ]; then
	echo "-- overlay $board_ov"
	cp -a "$board_ov/." "$rfs/"
fi
extra_ov="$(sed -n 's/^CONFIG_BL_ROOTFS_OVERLAY="\(.*\)"/\1/p' "$config" | head -n1)"
for ov in $extra_ov; do
	case "$ov" in /*) ;; *) ov="$root/$ov" ;; esac
	[ -d "$ov" ] || { echo "mkrootfs.sh: overlay not a directory: $ov" >&2; exit 1; }
	echo "-- overlay $ov"
	cp -a "$ov/." "$rfs/"
done

# Pack + size check against the board cap.
# Root-owned archive: the tree is staged as the build user, but on the device
# everything must belong to root (dropbear rejects an authorized_keys that is
# owned by anyone else, and uid 1000 does not exist there).
tar -czf "$out/rootfs.tar.gz" --owner=0 --group=0 --numeric-owner -C "$out" rootfs
size_kb="$(du -sk "$out/rootfs" | awk '{print $1}')"
cap_kb="$(( ${rootfs_mb:-32} * 1024 ))"
echo "-- rootfs : $size_kb KiB / ${rootfs_mb:-32} MiB cap"
[ "$size_kb" -le "$cap_kb" ] || echo "-- WARNING: rootfs exceeds cap" >&2
(cd "$out" && sha256sum rootfs.tar.gz pkglist.txt > SHA256SUMS)
echo "-- wrote $out/rootfs.tar.gz"
echo OK
