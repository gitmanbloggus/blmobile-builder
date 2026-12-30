#!/bin/sh
# bootstrap/20-packages-core.sh — build.sh + SPEC + vital/phase-2 recipes
# + bl-init.c + bl-fbv.c + vital manifest.
# Usage: sh bootstrap/20-packages-core.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
P="$root/packages"
mkdir -p "$P/vital" "$P/vital/files" "$P/bl-init/files" "$P/bl-fbv/files" "$P/bl-keymaps/files" \
	"$P/busybox" "$P/musl" "$P/libgcc" "$P/dropbear/files" "$P/e2fsprogs" "$P/wpa-supplicant" \
	"$P/wireless-tools" "$P/linux-firmware" "$P/zlib" "$P/libpng" "$P/libjpeg" "$P/bl-usbnet/files" \
	"$P/ca-certificates"

cat > "$P/vital/README" <<'EOF'
# vital — the minimal bootable set (BL_PROFILE_MINIMAL).
# Columns: package, RAM/resident note. Build: packages/build.sh [--arch A] vital
busybox   # static sh + applets, ~1-2 MB, no runtime deps
musl      # libc runtime from pinned toolchain (dynamic packages only)
bl-init   # PID1 + /etc, needs busybox /bin/sh
bl-keymaps  # console maps (trout proven) + rc.local.d loader hook
ca-certificates  # HTTPS bundle for wget/bpm (small, always present)
vital     # bpm entry for the base set itself (metapackage, builds last)
# Phone profile (not vital): bl-dialer, bl-sms — recipes land with the phone stack.
EOF
echo "vital/README ok"

cat > "$P/build.sh" <<'EOF'
#!/bin/sh
# packages/build.sh — build PKG.yml recipes into a bpm repo. POSIX sh.
# Usage: build.sh [--arch <armv4t|armv5te|armv6>] [--repo <dir>] [--dry-run] <pkg...>
#        build.sh [--arch ...] vital            # build packages/vital set
# Env contract for recipe scripts: $SRC (extracted source), $PKGDIR (staging
# rootfs-relative payload, or toolchain/host for host:true packages),
# $CC/$CFLAGS/$LDFLAGS/$SYSROOT (toolchain/env.sh, or native cc for host),
# $OVERLAY (merged staging of already-built deps). HOST tools also
# visible on PATH (toolchain/host/usr/bin). pkg-config is hermetic
# (PKG_CONFIG_PATH + SYSROOT_DIR point at the overlay).
# Output: <repo>/bpm-<arch>/<pkg>/{data.tar,files,version,info,dependencies,...}
# Version string: <version>.<release> (sorts with bpm ver_gt).
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
bpm_pack="$root/bpm/packager/rawbin/packager.sh"
bpm_index="$root/bpm/packager/rawbin/indexer.sh"

arch="armv5te"; repo="$root/packages/repo"; dry=0
pkgs=""; cc_ov=""; cflags_ov=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) arch="$2"; shift 2 ;;
		--repo) repo="$2"; shift 2 ;;
		--cc) cc_ov="$2"; shift 2 ;;
		--cflags) cflags_ov="$2"; shift 2 ;;
		--dry-run) dry=1; shift ;;
		-*) echo "usage: build.sh [--arch A] [--repo D] [--cc CC] [--cflags FLAGS] [--dry-run] <pkg...|vital>" >&2; exit 1 ;;
		*) pkgs="$pkgs $1"; shift ;;
	esac
done
[ -n "$pkgs" ] || { echo "usage: build.sh [--arch A] [--repo D] <pkg...|vital>" >&2; exit 1; }

# expand 'vital' from packages/vital/README manifest (first column)
expanded=""
for p in $pkgs; do
	if [ "$p" = "vital" ]; then
		while read -r name _rest; do
			case "$name" in ""|\#*) continue ;; esac
			expanded="$expanded $name"
		done < "$root/packages/vital/README"
	else
		expanded="$expanded $p"
	fi
done
pkgs="$expanded"

# --- PKG.yml accessors (flat keys, [a, b] lists, 'key: |' literal blocks) ---
pkg_get() { # <file> <key> -> scalar (first-colon split)
	awk -v k="$1" 'index($0, k ": ") == 1 { print substr($0, length(k) + 3); exit }' "$2"
}
pkg_list() { # <key> <file> -> space-separated (strips [ ] " and commas)
	pkg_get "$1" "$2" | tr -d '[]"' | tr ',' ' ' | tr -s ' '
}
pkg_block() { # <key> <out> <file> -> literal block (strip 2-space indent)
	: > "$2"
	awk -v k="$1" -v out="$2" '
		!inb && index($0, k ": |") == 1 { inb=1; next }
		inb && /^  / { print substr($0, 3) >> out; next }
		inb { exit }
	' "$3"
}

eval "$(sh "$root/toolchain/env.sh" --arch "$arch")"
[ -n "${BPM_ARCH:-}" ] || { echo "build.sh: toolchain env failed" >&2; exit 1; }
[ -n "$cc_ov" ] && CC="$cc_ov"
[ -n "$cflags_ov" ] && CFLAGS="$cflags_ov"

work="$root/packages/.work"
tarm="$root/packages/tar-me"
overlay="$work/sysroot-$arch"
mkdir -p "$work" "$tarm" "$overlay/usr/include" "$overlay/usr/lib"
# Deps merge their staging here (rootfs layout: headers under usr/include,
# libs under usr/lib); consumers pick it up automatically.
CFLAGS="$CFLAGS -I$overlay/usr/include"
LDFLAGS="${LDFLAGS:-} -L$overlay/usr/lib"
# Hermetic pkg-config: .pc files carry prefix=/usr (DESTDIR installs);
# SYSROOT_DIR rewrites them to the overlay. LIBDIR *replaces* pkg-config's
# built-in host search path (PATH alone would still leak host .pc files
# like libsystemd into cross configures).
export PKG_CONFIG_LIBDIR="$overlay/usr/lib/pkgconfig:$overlay/usr/share/pkgconfig"
export PKG_CONFIG_PATH="$overlay/usr/lib/pkgconfig:$overlay/usr/share/pkgconfig"
export PKG_CONFIG_SYSROOT_DIR="$overlay"
# System dirs first (after our host tools): third-party shims in PATH
# (e.g. a broken linuxbrew ld shadowing /usr/bin/ld) must never win.
export PATH="$root/toolchain/host/usr/bin:/usr/bin:/bin:/usr/sbin:/sbin:$PATH"
export CC CFLAGS LDFLAGS OVERLAY="$overlay"
export BLROOT="$root"

# dependency-first ordering: expand transitive depends, topo-sort.
order=""
visit() {
	case " $order_done " in *" $1 "*) return 0 ;; esac
	case " $order_busy " in *" $1 "*)
		echo "build.sh: circular dep involving $1" >&2; return 1 ;;
	esac
	[ -f "$root/packages/$1/PKG.yml" ] || { echo "build.sh: no recipe for dep $1" >&2; return 1; }
	order_busy="$order_busy $1"
	for d in $(pkg_list depends "$root/packages/$1/PKG.yml"); do
		visit "$d" || return 1
	done
	# Host tools (e.g. b43-fwcutter) can be named in makedepends too.
	# Skip legacy *-host labels that have no recipe of their own.
	for d in $(pkg_list makedepends "$root/packages/$1/PKG.yml"); do
		[ -f "$root/packages/$d/PKG.yml" ] || continue
		visit "$d" || return 1
	done
	order_busy="${order_busy% $1}"
	case " $order_done " in *" $1 "*) : ;; *) order="$order $1"; order_done="$order_done $1" ;; esac
}
order_done=""; order_busy=""
for p in $pkgs; do visit "$p" || exit 1; done
if [ "$dry" -eq 1 ]; then echo "-- build order:$order"; fi

build_one() {
	p="$1"
	yml="$root/packages/$p/PKG.yml"
	[ -f "$yml" ] || { echo "build.sh: no recipe $yml" >&2; return 1; }
	name="$(pkg_get name "$yml")"; ver="$(pkg_get version "$yml")"; rel="$(pkg_get release "$yml")"
	[ -n "$name" ] && [ -n "$ver" ] && [ -n "$rel" ] || { echo "build.sh: $p missing name/version/release" >&2; return 1; }
	bpmver="$ver.$rel"

	# arch gate
	parch="$(pkg_list arch "$yml")"
	ok=0
	for a in $parch; do
		[ "$a" = "any" ] || [ "$a" = "$arch" ] && ok=1
	done
	[ "$ok" -eq 1 ] || { echo "-- SKIP $p: arch [$parch] excludes $arch"; return 0; }

	echo "== $name $bpmver [$arch] =="
	[ "$dry" -eq 1 ] && { echo "-- dry-run: recipe parses OK (depends: $(pkg_list depends "$yml"))"; return 0; }

	# host:true packages build native (host cc) into toolchain/host/
	# (build tools like bdftopcf) and skip repo packing. Scoped: save
	# and restore the cross flags so later packages are unaffected.
	ishost="$(pkg_get host "$yml")"
	pw="$work/$name"
	rm -rf "$pw"; mkdir -p "$pw/stage" "$pw/src"
	export PKGFILES="$root/packages/$p/files"
	save_cc="$CC"; save_cflags="$CFLAGS"; save_ldflags="$LDFLAGS"
	save_pcp="$PKG_CONFIG_PATH"; save_pcs="$PKG_CONFIG_SYSROOT_DIR"; save_pcl="$PKG_CONFIG_LIBDIR"
	if [ "$ishost" = "true" ]; then
		CC="cc"; CFLAGS="-O2"; LDFLAGS=""; export CC CFLAGS LDFLAGS
		# host builds must not see the cross pkg-config sysroot
		unset PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR
		export PKGDIR="$root/toolchain/host" SRC="$pw/src"
	else
		export PKGDIR="$pw/stage" SRC="$pw/src"
	fi

	# source: URL | local (files/) | toolchain (sysroot)
	src="$(pkg_get source "$yml")"
	case "$src" in
		http*|ftp*)
			[ -n "$src" ] || { echo "build.sh: $p has no source" >&2; return 1; }
			wget -O "$pw/upstream.tar" -q "$src" || { echo "build.sh: fetch failed $src" >&2; return 1; }
			sha="$(pkg_get sha256 "$yml")"
			if [ -n "$sha" ] && [ "$sha" != "skip" ]; then
				got="$(sha256sum "$pw/upstream.tar" | awk '{print $1}')"
				[ "$got" = "$sha" ] || { echo "build.sh: SHA256 MISMATCH $p" >&2; return 1; }
			else
				echo "-- WARNING: no sha256 for $p (got $(sha256sum "$pw/upstream.tar" | awk '{print $1}'))" >&2
			fi
			if tar -tf "$pw/upstream.tar" >/dev/null 2>&1; then
				tar -xf "$pw/upstream.tar" -C "$pw/src" --strip-components=1
			else
				# plain file source (e.g. ca-certificates): stage as-is
				cp "$pw/upstream.tar" "$pw/src/upstream"
			fi
			;;
		local) cp -r "$root/packages/$p/files/." "$pw/src/" ;;
		toolchain) : ;;
		*) echo "build.sh: $p unknown source '$src'" >&2; return 1 ;;
	esac

	# recipe patches
	if [ -d "$root/packages/$p/patches" ]; then
		for pt in "$root/packages/$p"/patches/*.patch; do
			[ -f "$pt" ] || continue
			patch -d "$pw/src" -p1 --forward < "$pt" || return 1
		done
	fi

	# refresh pre-musl config.sub/guess (old Xorg tarballs reject
	# arm-linux-musleabi). Host automake provides a current copy.
	for cs in /usr/share/automake-*/config.sub /usr/share/libtool/build-aux/config.sub; do
		[ -f "$cs" ] && { CONF_REFRESH="$cs"; break; }
	done
	if [ -n "${CONF_REFRESH:-}" ]; then
		[ -f "$pw/src/config.sub" ] && cp -f "$CONF_REFRESH" "$pw/src/config.sub"
		cg="${CONF_REFRESH%.sub}.guess"
		[ -f "$pw/src/config.guess" ] && [ -f "$cg" ] && cp -f "$cg" "$pw/src/config.guess"
	fi

	pkg_block build "$pw/run-build.sh" "$yml"
	pkg_block package "$pw/run-package.sh" "$yml"
	[ -s "$pw/run-build.sh" ] || { echo "build.sh: $p has no build: block" >&2; return 1; }
	[ -s "$pw/run-package.sh" ] || { echo "build.sh: $p has no package: block" >&2; return 1; }
	(cd "$pw/src" && sh "$pw/run-build.sh") || return 1
	(cd "$pw/src" && sh "$pw/run-package.sh") || return 1
	CC="$save_cc"; CFLAGS="$save_cflags"; LDFLAGS="$save_ldflags"
	PKG_CONFIG_PATH="$save_pcp"; PKG_CONFIG_SYSROOT_DIR="$save_pcs"; PKG_CONFIG_LIBDIR="$save_pcl"
	export CC CFLAGS LDFLAGS PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR
	if [ "$ishost" != "true" ] && [ -z "$(ls -A "$pw/stage" 2>/dev/null)" ]; then
		echo "build.sh: $p staged nothing — refusing to pack" >&2; return 1
	fi

	if [ "$ishost" = "true" ]; then
		echo "-- host-installed $name"
		return 0
	fi

	# bpm metadata
	desc="$(pkg_get desc "$yml")"; lic="$(pkg_get license "$yml")"
	printf 'name: %s\nversion: %s\n%s\nlicense: %s\n' "$name" "$bpmver" "$desc" "$lic" > "$pw/info"
	pkg_list depends "$yml" | tr ' ' '\n' | grep -v '^$' > "$pw/deps" || : > "$pw/deps"
	if [ -f "$root/packages/$p/files/postinstall" ]; then
		cp "$root/packages/$p/files/postinstall" "$pw/postinstall"
	fi

	# pack via bpm rawbin packager (non-interactive).
	# packager runs in a dir containing staging/$name, emits tar-me/$name.
	pkwork="$tarm/.pack-$name"
	rm -rf "$pkwork"; mkdir -p "$pkwork"
	cp -r "$pw/stage/." "$pkwork/$name/"
	if [ -f "$pw/postinstall" ]; then post_arg="-p $pw/postinstall"; else post_arg=""; fi
	# shellcheck disable=SC2086
	(cd "$pkwork" && VERSION="$bpmver" sh "$bpm_pack" -y \
		-n "$name" -v "$bpmver" -i "$pw/info" -d "$pw/deps" $post_arg) || return 1
	rm -rf "$tarm/$name"
	mv "$pkwork/tar-me/$name" "$tarm/$name" || return 1
	rm -rf "$pkwork"
	# bpm's packager lists regular files only; removal must also cover
	# symlinks (busybox applets, mkfs.extN). Regenerate from staging.
	(cd "$pw/stage" && find . \( -type f -o -type l \) -print | grep -v '^\./files$' | sort > "$tarm/$name/files")
	echo "-- packed $name $bpmver"
	# merge staging into the shared overlay for dependents
	cp -r "$pw/stage/." "$overlay/"
}

fail=0
for p in $order; do build_one "$p" || fail=1; done
[ "$fail" -ne 0 ] && exit 1

if [ "$dry" -eq 0 ]; then
	sh "$bpm_index" "$tarm" "$repo" "$BPM_ARCH"
	echo "repo: $repo/bpm-$BPM_ARCH/"
fi
EOF
chmod +x "$P/build.sh"
echo "build.sh ok"

cat > "$P/SPEC.md" <<'EOF'
# `packages/` — Package Recipes

Source recipes consumed by `bpm` (external project, symlinked at repo root). One dir = one package.

## Layout

```text
packages/
  SPEC.md
  build.sh           # build recipes -> bpm repo (parses PKG.yml, packs via bpm packager, indexes)
  vital/README       # manifest of the minimal bootable set (busybox, musl, bl-init)
  <pkgname>/
    PKG.yml        # recipe (required)
    patches/*.patch (optional)
    files/*        # init scripts, udev rules, in-repo sources for source: local
```

## `build.sh` flow

```sh
packages/build.sh [--arch armv5te] [--repo packages/repo] [--dry-run] vital
packages/build.sh --arch armv6 bl-init
```

Per recipe: arch gate → fetch `source:` (URL with sha256, `local`
from `files/`, `toolchain` from `$SYSROOT`; plain-file URLs land as
`$SRC/upstream`) → run `build: |` then `package: |` with `$SRC`
(extracted source), `$PKGDIR` (staging payload), `$CC`/`$CFLAGS`/
`$LDFLAGS`/`$SYSROOT` (from `toolchain/env.sh`), `$OVERLAY` (merged
staging of already-built deps: headers `usr/include`, libs `usr/lib`)
→ write `info`/`dependencies` → `bpm packager.sh -y` → `bpm
indexer.sh` lays `repo/bpm-<arch>/`. `--cc/--cflags` override the
toolchain (native recipe debugging only). Depends build first
(transitive, topo-sorted); `--dry-run` prints the order.

Version string shipped to bpm is `<version>.<release>` so bpm's
`ver_gt` orders release bumps. Recipe `build: |`/`package: |` blocks
must keep every line 2-space indented — no heredocs or other
unindented constructs (the block ends at the first line without
leading spaces); use `printf` for multi-line files. Empty staging
refuses to pack.

## Arch tiers

`arch:` gates per CPU tier: `armv4t` (ARM7TDMI) < `armv5te` (ARM9) <
`armv6` (ARM11, highest/preferred). Most recipes list all three; `musl`
is `armv4t`/`armv5te`-only (ARM11 boards use period armel + the arm32l
static-busybox fallback for now). ARM7/ARM9 can fail on software that
assumes ARMv6+ — gate such recipes `arch: [armv6]` with a comment.

## Firmware policy (`linux-firmware`)

Upstream ships one giant tarball; the recipe stages only the
board-relevant subset (`ti-connectivity/wl1251-fw.bin` for htc-dream,
`brcm/*4329*` for htc-hd2, `libertas/*` SDIO era coverage) plus
`WHENCE` and the matching `LICENCE.*` files under
`/usr/share/doc/linux-firmware`. Per-device NVS/calibration
(`*-nvs.bin`, brcm `.txt`) is NEVER staged here — `bin/SPEC.md` rule 4
(extract from the live device at bring-up). The `build:` block asserts
every staged path so upstream layout drift fails loudly.

## Compat toolkit (gtk1/gtk2/sdl)

Last autotools releases throughout, static world throughout: new
software can be patched against these headers/libs, and old
applications build and run without extra work. `.pc` `Libs:` lines are
flattened with transitive deps (same convention as cairo/pango) so
consumers link without `--static` queries. Cross-install notes live in
the recipes: gtk1 probes glib via `glib-config` (overlay `usr/bin` goes
on `PATH`); gtk2's icon-cache rebuild rule is maintainer-mode-only and
its immodules hook skips when cross-compiling; SDL audio backends are
off (dummy audio) for determinism.

## The `vital` metapackage

Every package on the device must have a bpm entry (`mkrootfs.sh`
writes `/usr/share/bpm/packages/<name>/` per staged package) — without
a recipe the base set itself would be invisible to `bpm list`. The
`vital` recipe (selected by every profile, listed in
`packages/vital/README` so `build.sh vital` includes it) stages only
`/usr/share/vital/manifest` and depends on the base set. `musl` is
deliberately not a dep: it is arch-gated and would mistrack on armv6.

## Xorg server + drivers (DDX exception to the static world)

`xserver` builds both the Xorg server and Xfbdev; the Xorg SDK
(`xorg-server.pc` + headers) it installs is what driver recipes build
against. Xorg driver modules (`xf86-video-msm`, `xf86-input-evdev`)
are the one exception to static linking: the server `dlopen()`s them,
so they build shared (no `--disable-shared`) and install under
`/usr/lib/xorg/modules/`. Everything they link statically stays
static. `msm` needs the MSM kernel headers vendored (`files/`, no
trout source tree exists — see that recipe's `PROVENANCE`) and an
ARM11 no-neon patch set; `evdev` needs libudev (eudev, daemon off),
libevdev and mtdev.
EOF
echo "SPEC ok"

# --- busybox 1.36.1 r3 ---
cat > "$P/busybox/PKG.yml" <<'EOF'
name: busybox
version: 1.36.1
release: 3
desc: Swiss-army shell + applets, wget-HTTPS via internal TLS (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://busybox.net/downloads/busybox-1.36.1.tar.bz2
sha256: b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314
depends: []
makedepends: []
build: |
  make defconfig
  sed -i -e 's/# CONFIG_STATIC is not set/CONFIG_STATIC=y/' -e 's/^CONFIG_EJECT=y/# CONFIG_EJECT is not set/' .config
  sed -i -e 's/# CONFIG_MDEV is not set/CONFIG_MDEV=y/' -e 's/# CONFIG_GETTY is not set/CONFIG_GETTY=y/' -e 's/# CONFIG_LOADKMAP is not set/CONFIG_LOADKMAP=y/' .config
  sed -i -e 's/# CONFIG_FEATURE_WGET_HTTPS is not set/CONFIG_FEATURE_WGET_HTTPS=y/' .config
  yes "" | make oldconfig > /dev/null
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) CROSS_COMPILE="$CROSS_COMPILE" CFLAGS="$CFLAGS"
package: |
  make CONFIG_PREFIX="$PKGDIR" install
  rm -f "$PKGDIR"/sbin/init
size_budget_kb: 2048
EOF
# eject needs scsi/sg.h, dropped from kernel UAPI in 4.15+;
# no ATAPI trays on phones anyway. Static: no libc path issues.
# FEATURE_WGET_HTTPS: encrypted transport via internal TLS code.
# NOTE: busybox TLS does not verify certificates (no CA path);
# real authentication on-device is SSH (dropbear host keys).

# --- musl 1.1.24 r1 ---
cat > "$P/musl/PKG.yml" <<'EOF'
name: musl
version: 1.1.24
release: 1
desc: musl libc runtime staged from the pinned toolchain
license: MIT
# armv6 (ARM11 highest tier) excluded on purpose: ARM11 boards use period
# armel/glibc userland + the arm32l static-busybox fallback (no musl repo yet).
arch: [armv4t, armv5te]
source: toolchain
sha256: skip
depends: []
makedepends: []
build: |
  libc="$(find "$SYSROOT" -name 'libc.so' 2>/dev/null | head -n1)"
  [ -n "$libc" ] || { echo "musl: no libc.so under SYSROOT=$SYSROOT" >&2; exit 1; }
  echo "$libc" > .libc-path
  echo "musl: using $libc"
package: |
  libc="$(cat .libc-path)"
  libdir="$(dirname "$libc")"
  mkdir -p "$PKGDIR/lib"
  cp "$libc" "$PKGDIR/lib/"
  for ld in "$libdir"/ld-musl-*.so.1; do
    [ -e "$ld" ] && cp -P "$ld" "$PKGDIR/lib/"
  done
  true
size_budget_kb: 1024
EOF

# --- libgcc 4.9.4 r1 (toolchain runtime) ---
cat > "$P/libgcc/PKG.yml" <<'EOF'
name: libgcc
version: 4.9.4
release: 1
desc: GCC runtime for C++ unwinding/division helpers (from pinned toolchain)
license: GPL-3.0
arch: [armv4t, armv5te, armv6]
source: toolchain
sha256: skip
depends: []
makedepends: []
build: |
  lib="$(find "$SYSROOT/lib" -name 'libgcc_s.so.1' 2>/dev/null | head -n1)"
  [ -n "$lib" ] || { echo "libgcc: no libgcc_s.so.1 under SYSROOT=$SYSROOT" >&2; exit 1; }
  echo "$lib" > .libgcc-path
  echo "libgcc: using $lib"
package: |
  lib="$(cat .libgcc-path)"
  mkdir -p "$PKGDIR/lib"
  cp -P "$lib" "$PKGDIR/lib/"
  true
size_budget_kb: 128
EOF
echo "busybox+musl+libgcc recipes ok"

# --- bl-init 0.1.0 r5 ---
cat > "$P/bl-init/PKG.yml" <<'EOF'
name: bl-init
version: 0.1.0
release: 11
desc: Minimal PID1 + base /etc for Balloon Linux Mobile
license: MIT
arch: [any]
source: local
sha256: skip
depends: [busybox]
makedepends: []
build: |
  "$CC" $CFLAGS -static -Os -o bl-init bl-init.c
  ls -l bl-init
package: |
  install -Dm755 bl-init "$PKGDIR/sbin/init"
  install -Dm644 fstab "$PKGDIR/etc/fstab"
  install -Dm644 hostname "$PKGDIR/etc/hostname"
  install -Dm644 passwd "$PKGDIR/etc/passwd"
  install -Dm600 shadow "$PKGDIR/etc/shadow"
  install -Dm755 rc.local "$PKGDIR/etc/rc.local"
  mkdir -p "$PKGDIR/root/.ssh"
  chmod 700 "$PKGDIR/root/.ssh"
size_budget_kb: 128
EOF

cat > "$P/bl-init/files/bl-init.c" <<'EOF'
/* bl-init: minimal PID 1 for Balloon Linux Mobile.
 * Mounts proc/sys/dev, sets hostname, runs /etc/rc.local, then keeps a
 * root shell on /dev/console respawned forever. Static, -Os, no deps.
 * /bin/sh comes from the busybox package (see ../../busybox/PKG.yml).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>

static void domount(const char *src, const char *tgt, const char *fs,
		    unsigned long flags, const char *data)
{
	if (mount(src, tgt, fs, flags, data) != 0) {
		/* devtmpfs may be missing on NOMMU/2.4 trees; try tmpfs */
		if (strcmp(fs, "devtmpfs") == 0)
			mount("none", tgt, "tmpfs", flags, "mode=0755");
	}
}

static void consolesetup(void)
{
	int fd = open("/dev/console", O_RDWR);
	if (fd < 0)
		return;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2)
		close(fd);
}

int main(void)
{
	FILE *f;
	char host[64];
	pid_t pid;
	int st;

	if (getpid() != 1) {
		fprintf(stderr, "bl-init: only useful as PID 1\n");
		return 1;
	}
	signal(SIGCHLD, SIG_DFL);

	/* PID1 inherits the kernel's near-empty environment; hooks and
	 * system() calls need a usable PATH (this was silently breaking
	 * rc.local.d hooks: `loadkmap: not found`). */
	setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);

	domount("proc", "/proc", "proc", 0, "nosuid,noexec,nodev");
	domount("sysfs", "/sys", "sysfs", 0, "nosuid,noexec,nodev");
	domount("devtmpfs", "/dev", "devtmpfs", 0, "mode=0755,nosuid");
	mkdir("/dev/pts", 0755);
	domount("devpts", "/dev/pts", "devpts", 0, "mode=0620,gid=5,nosuid,noexec");
	/* Writable scratch: root arrives read-only (kernel default and our
	 * initramfs both mount ro); hooks and status files need /tmp. */
	domount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777,nosuid,nodev");
	mount("/", "/", 0, MS_REMOUNT, 0);
	/* Loopback is declared in /etc/network/interfaces but nothing runs
	 * ifup: bring it here so TCP-to-self (X over 127.0.0.1, local IPC)
	 * works from first boot. */
	system("ip link set lo up >/dev/null 2>&1; ip addr add 127.0.0.1/8 dev lo >/dev/null 2>&1");

	f = fopen("/etc/hostname", "r");
	if (f) {
		if (fgets(host, sizeof host, f)) {
			host[strcspn(host, "\r\n")] = 0;
			if (*host)
				sethostname(host, strlen(host));
		}
		fclose(f);
	}
	if (access("/dev/console", F_OK) != 0) {
		/* No devtmpfs (pre-2.6.32 kernels, e.g. trout): /dev is an
		 * empty tmpfs, so populate it via busybox mdev. */
		system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	}
	/* mdev is unreliable here, so every node that matters is created
	 * statically below (plus an mdev pass for anything dynamic). */
	system("mdev -s 2>/dev/null || /bin/busybox mdev -s 2>/dev/null");
	{
		static const struct { const char *n; int blk; mode_t m; int ma, mi; } t[] = {
			/* mem/misc */
			{ "mem", 0, 0640, 1, 1 }, { "kmem", 0, 0640, 1, 2 },
			{ "null", 0, 0666, 1, 3 }, { "port", 0, 0640, 1, 4 },
			{ "zero", 0, 0666, 1, 5 }, { "full", 0, 0666, 1, 7 },
			{ "random", 0, 0666, 1, 8 }, { "urandom", 0, 0666, 1, 9 },
			{ "kmsg", 0, 0644, 1, 11 },
			/* pty / console / VTs */
			{ "ptmx", 0, 0666, 5, 2 }, { "tty", 0, 0666, 5, 0 },
			{ "console", 0, 0600, 5, 1 },
			{ "mice", 0, 0644, 10, 63 }, { "fuse", 0, 0666, 10, 229 },
			/* framebuffer */
			{ "fb0", 0, 0660, 29, 0 },
			/* SD/MMC (keep root + siblings present even if mdev sulks) */
			{ "mmcblk0", 1, 0660, 179, 0 }, { "mmcblk0p1", 1, 0660, 179, 1 },
			{ "mmcblk0p2", 1, 0660, 179, 2 }, { "mmcblk0p3", 1, 0660, 179, 3 },
		};
		char p[64];
		unsigned i, k;
		for (i = 0; i < sizeof t / sizeof t[0]; i++) {
			snprintf(p, sizeof p, "/dev/%s", t[i].n);
			/* A stale regular file here (born from a redirect on
			 * an old boot without nodes) would block mknod and
			 * silently eat writes forever: remove first. */
			unlink(p);
			mknod(p, (t[i].blk ? S_IFBLK : S_IFCHR) | t[i].m,
			      makedev(t[i].ma, t[i].mi));
		}
		mkdir("/dev/input", 0755);
		mkdir("/dev/pts", 0755);
		for (k = 0; k < 64; k++) { /* all VTs: X takes a fresh one */
			snprintf(p, sizeof p, "/dev/tty%u", k);
			mknod(p, S_IFCHR | 0620, makedev(4, k));
		}
		for (k = 0; k < 4; k++) { /* serial */
			snprintf(p, sizeof p, "/dev/ttyS%u", k);
			mknod(p, S_IFCHR | 0620, makedev(4, 64 + k));
		}
		for (k = 0; k < 8; k++) { /* loop */
			snprintf(p, sizeof p, "/dev/loop%u", k);
			mknod(p, S_IFBLK | 0660, makedev(7, k));
		}
		for (k = 0; k < 8; k++) { /* input events (trout: 5, minors 64+) */
			snprintf(p, sizeof p, "/dev/input/event%u", k);
			mknod(p, S_IFCHR | 0660, makedev(13, 64 + k));
		}
	}
	consolesetup();
	printf("\nballoon linux mobile — /etc/rc.local next\n");
	if (access("/etc/rc.local", X_OK) == 0)
		system("/etc/rc.local");

	for (;;) {
		pid = fork();
		if (pid == 0) {
			setsid();
			execl("/bin/sh", "sh", "-l", (char *)0);
			_exit(127);
		}
		if (pid < 0) {
			sleep(5);
			continue;
		}
		while (waitpid(pid, &st, 0) < 0)
			;
		printf("bl-init: shell exited, respawning\n");
		sleep(1);
	}
	return 0;
}
EOF

cat > "$P/bl-init/files/fstab" <<'EOF'
proc  /proc proc  nosuid,noexec,nodev 0 0
sysfs /sys  sysfs nosuid,noexec,nodev 0 0
devtmpfs /dev devtmpfs mode=0755,nosuid 0 0
devpts /dev/pts devpts mode=0620,gid=5,nosuid,noexec 0 0
EOF
cat > "$P/bl-init/files/hostname" <<'EOF'
blmobile
EOF
cat > "$P/bl-init/files/passwd" <<'EOF'
root:x:0:0:root:/root:/bin/sh
EOF
cat > "$P/bl-init/files/shadow" <<'EOF'
root:$6$blmobile$DgNp/I7hi3VcDlzn.xRRyoShCRDiz.O1f/FSsmE8su.JP7KH9U47my7BNbqQughPQ4akIht4M1E7JhIzWBbaU/:18000:0:99999:7:::
EOF
cat > "$P/bl-init/files/rc.local" <<'EOF'
#!/bin/sh
# bl-init first-boot hook. Board hooks append below the marker.
echo "rc.local: balloon linux mobile alive"
for h in /etc/rc.local.d/*.sh; do
	[ -x "$h" ] || continue
	"$h"
done
EOF
echo "bl-init ok"

# --- bl-keymaps 0.1.0 r2 (kmap copied from full-lenny like other copies) ---
cat > "$P/bl-keymaps/PKG.yml" <<'EOF'
name: bl-keymaps
version: 0.1.0
release: 3
desc: Console keymaps + board loader hook (trout first)
license: MIT
arch: [any]
source: local
sha256: skip
depends: [busybox]
makedepends: [loadkeys-host]
build: |
  command -v loadkeys >/dev/null || { echo "bl-keymaps: host 'loadkeys' (kbd) required" >&2; exit 1; }
  # Every code the board driver emits must be defined: loadkmap installs
  # exactly what is in the map, omissions stay dead (Enter/Backspace/Alt
  # lesson, Sep 2026). v3 set: 14 28 42 54 56 57 59 100 102 114 115 127 139 158 215 231.
  for c in 1 14 15 28 29 42 54 56 57 58 59 97 100 102 114 115 127 139 158 215 231; do
    grep -qE "^keycode +$c( |\t|=)" trout.kmap || { echo "bl-keymaps: keycode $c missing from trout.kmap" >&2; exit 1; }
  done
  loadkeys -b trout.kmap > trout.bmap
  ls -l trout.bmap
package: |
  install -Dm644 trout.kmap "$PKGDIR/etc/console/maps/trout.kmap"
  install -Dm644 trout.bmap "$PKGDIR/etc/console/maps/trout.bmap"
  install -Dm755 10-keymap.sh "$PKGDIR/etc/rc.local.d/10-keymap.sh"
size_budget_kb: 64
EOF

cat > "$P/bl-keymaps/files/10-keymap.sh" <<'EOF'
#!/bin/sh
# rc.local.d hook from bl-keymaps: load the board console keymap.
# Prefers busybox loadkmap (binary map); falls back to kbd loadkeys.
# Add boards here as maps land in /etc/console/maps/.
# Result (loaded:<map> / missing:<tool>) goes to /tmp/keymap.status
# so a blind boot can report what happened via SSH later.
# Also appended to /var/log/keymap-boot.log (PERSISTENT on SD) so a
# headless boot with dead keys is debuggable via host SD mount.
KLOG=/var/log/keymap-boot.log
mkdir -p /var/log
kl() { echo "$*" >> "$KLOG"; echo "$*" > /tmp/keymap.status; }
board=""
if grep -qi "hardware.*:.*trout" /proc/cpuinfo 2>/dev/null; then
	board="trout"
fi
if [ -z "$board" ]; then
	kl "skipped:no-board"
	exit 0
fi
if [ -f "/etc/console/maps/$board.bmap" ] && command -v loadkmap >/dev/null 2>&1; then
	if loadkmap < "/etc/console/maps/$board.bmap" >>"$KLOG" 2>&1; then
		kl "loaded:$board(loadkmap)"
	else
		kl "failed:$board(loadkmap)"
	fi
elif [ -f "/etc/console/maps/$board.kmap" ] && command -v loadkeys >/dev/null 2>&1; then
	if loadkeys "/etc/console/maps/$board.kmap" 2>/dev/null; then
		kl "loaded:$board(loadkeys)"
	else
		kl "failed:$board(loadkeys)"
	fi
else
	kl "missing:loader"
fi
EOF
chmod +x "$P/bl-keymaps/files/10-keymap.sh"
if [ -f /home/brewmasters/Projects/full-lenny-on-dream/rootfs/console/trout.kmap ]; then
	cp /home/brewmasters/Projects/full-lenny-on-dream/rootfs/console/trout.kmap "$P/bl-keymaps/files/"
	echo "trout.kmap copied"
	# The full-lenny map covers letters/digits only. Every code the board
	# driver emits must be defined: loadkmap installs exactly what's here,
	# omissions stay dead (Enter/Backspace/Alt lesson, Sep 2026).
	cat >> "$P/bl-keymaps/files/trout.kmap" <<'KMAPEOF'

# --- control + phone keys (every code trout-keypad-v3 emits must be
# defined: loadkmap installs exactly what's here, omissions stay dead) ---
keycode   1 = Escape
keycode  14 = Delete
keycode  15 = Tab
keycode  28 = Return
keycode  29 = Control
keycode  42 = Shift
keycode  54 = Shift
keycode  56 = Alt
keycode  57 = space
keycode  58 = Caps_Lock
keycode  59 = F1
keycode  97 = Control
keycode 100 = AltGr
keycode 102 = Home
keycode 114 = F11
keycode 115 = F12
keycode 127 = Compose
keycode 139 = F10
keycode 158 = Escape
keycode 215 = F8
keycode 231 = F7
KMAPEOF
	echo "trout.kmap control keys appended"
else
	echo "trout.kmap MISSING (full-lenny tree not found)" >&2; exit 1
fi
echo "bl-keymaps ok"

# --- bl-fbv 0.1.0 r1 ---
cat > "$P/bl-fbv/PKG.yml" <<'EOF'
name: bl-fbv
version: 0.1.0
release: 1
desc: Minimal framebuffer image viewer (PNG/JPEG, static)
license: MIT
arch: [armv4t, armv5te, armv6]
source: local
sha256: skip
depends: [libpng, libjpeg, zlib]
makedepends: []
build: |
  "$CC" $CFLAGS $LDFLAGS -Os -static -o bl-fbv bl-fbv.c -lpng -ljpeg -lz -lm
  ls -l bl-fbv
package: |
  install -Dm755 bl-fbv "$PKGDIR/usr/bin/bl-fbv"
size_budget_kb: 512
EOF

cat > "$P/bl-fbv/files/bl-fbv.c" <<'EOF'
/* bl-fbv: minimal framebuffer image viewer (PNG/JPEG) for Balloon Linux Mobile.
 * Fit-to-screen (nearest neighbor), 16/32bpp via fb bitfields, wait-key.
 * Static, -Os. Usage: bl-fbv <image.png|image.jpg>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <png.h>
#include <jpeglib.h>
#include <setjmp.h>

static int fb_fd = -1;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static unsigned char *fbmem;
static size_t fbsize;

struct img { int w, h; unsigned char *rgb; };

static void die(const char *m) { fprintf(stderr, "bl-fbv: %s\n", m); exit(1); }

static int has_ext(const char *p, const char *e)
{
	size_t n = strlen(p), m = strlen(e);
	return n > m && strcasecmp(p + n - m, e) == 0;
}

static struct img read_png(const char *path)
{
	struct img im = {0, 0, 0};
	FILE *f = fopen(path, "rb");
	png_structp pp;
	png_infop pi;
	if (!f) die("open");
	pp = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, 0);
	if (!pp) die("png init");
	pi = png_create_info_struct(pp);
	if (!pi) die("png init");
	if (setjmp(png_jmpbuf(pp))) die("png decode");
	png_init_io(pp, f);
	png_read_info(pp, pi);
	im.w = png_get_image_width(pp, pi);
	im.h = png_get_image_height(pp, pi);
	png_set_strip_16(pp);
	png_set_strip_alpha(pp);
	png_set_expand(pp);
	{
		png_bytep *rows = malloc(sizeof *rows * im.h);
		unsigned i;
		im.rgb = malloc((size_t)im.w * im.h * 3);
		if (!rows || !im.rgb) die("oom");
		for (i = 0; i < (unsigned)im.h; i++)
			rows[i] = im.rgb + (size_t)i * im.w * 3;
		png_read_image(pp, rows);
		png_read_end(pp, 0);
		free(rows);
	}
	png_destroy_read_struct(&pp, &pi, 0);
	fclose(f);
	return im;
}

struct jerr { struct jpeg_error_mgr pub; jmp_buf b; };

static void jfail(j_common_ptr c)
{
	struct jerr *e = (struct jerr *)c->err;
	longjmp(e->b, 1);
}

static struct img read_jpg(const char *path)
{
	struct img im = {0, 0, 0};
	struct jpeg_decompress_struct c;
	struct jerr e;
	FILE *f = fopen(path, "rb");
	if (!f) die("open");
	c.err = jpeg_std_error(&e.pub);
	e.pub.error_exit = jfail;
	if (setjmp(e.b)) die("jpeg decode");
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	c.out_color_space = JCS_RGB;
	jpeg_start_decompress(&c);
	im.w = c.output_width;
	im.h = c.output_height;
	im.rgb = malloc((size_t)im.w * im.h * 3);
	if (!im.rgb) die("oom");
	while (c.output_scanline < c.output_height) {
		JSAMPROW r = im.rgb + (size_t)c.output_scanline * im.w * 3;
		jpeg_read_scanlines(&c, &r, 1);
	}
	jpeg_finish_decompress(&c);
	jpeg_destroy_decompress(&c);
	fclose(f);
	return im;
}

static unsigned long packpx(unsigned r, unsigned g, unsigned b)
{
	unsigned long p = 0;
	p |= ((r >> (8 - vi.red.length)) << vi.red.offset);
	p |= ((g >> (8 - vi.green.length)) << vi.green.offset);
	p |= ((b >> (8 - vi.blue.length)) << vi.blue.offset);
	return p;
}

static void blit(struct img *im)
{
	int dw = vi.xres, dh = vi.yres, bpp = vi.bits_per_pixel / 8;
	int x0, y0, x, y;
	if (bpp != 2 && bpp != 4) die("only 16/32bpp supported");
	if (im->w > dw || im->h > dh) {
		/* fit-to-screen, keep aspect */
		if (im->w * dh > dw * im->h) dh = dw * im->h / im->w;
		else dw = dh * im->w / im->h;
	}
	x0 = (vi.xres - dw) / 2;
	y0 = (vi.yres - dh) / 2;
	for (y = 0; y < dh; y++) {
		int sy = y * im->h / dh;
		for (x = 0; x < dw; x++) {
			int sx = x * im->w / dw;
			unsigned char *s = im->rgb + ((size_t)sy * im->w + sx) * 3;
			unsigned long p = packpx(s[0], s[1], s[2]);
			unsigned char *d = fbmem + ((size_t)(y0 + y) * fi.line_length) + (x0 + x) * bpp;
			if (bpp == 2) {
				d[0] = p & 0xff; d[1] = (p >> 8) & 0xff;
			} else {
				d[0] = p & 0xff; d[1] = (p >> 8) & 0xff;
				d[2] = (p >> 16) & 0xff; d[3] = (p >> 24) & 0xff;
			}
		}
	}
}

static void waitkey(void)
{
	struct termios oldt, rawt;
	char c = 0;
	if (tcgetattr(0, &oldt) != 0) { sleep(5); return; }
	rawt = oldt;
	rawt.c_lflag &= ~(ICANON | ECHO);
	tcsetattr(0, TCSANOW, &rawt);
	read(0, &c, 1);
	tcsetattr(0, TCSANOW, &oldt);
}

int main(int argc, char **argv)
{
	struct img im;
	if (argc != 2) { fprintf(stderr, "usage: bl-fbv <image>\n"); return 1; }
	fb_fd = open("/dev/fb0", O_RDWR);
	if (fb_fd < 0) die("no /dev/fb0 (run mdev first?)");
	if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vi) ||
	    ioctl(fb_fd, FBIOGET_FSCREENINFO, &fi))
		die("fb ioctl");
	fbsize = fi.smem_len;
	fbmem = mmap(0, fbsize, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
	if (fbmem == MAP_FAILED) die("mmap fb");
	if (has_ext(argv[1], ".png"))
		im = read_png(argv[1]);
	else
		im = read_jpg(argv[1]);
	printf("bl-fbv: %dx%d -> %dx%dx%d\n", im.w, im.h,
	       vi.xres, vi.yres, vi.bits_per_pixel);
	blit(&im);
	waitkey();
	return 0;
}
EOF
echo "bl-fbv ok"

# --- zlib 1.3.1 r1 (github mirror; zlib.net 404s) ---
cat > "$P/zlib/PKG.yml" <<'EOF'
name: zlib
version: 1.3.1
release: 1
desc: Compression library (static, for libpng/dropbear)
license: Zlib
arch: [armv4t, armv5te, armv6]
source: https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
sha256: 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
depends: []
makedepends: []
build: |
  CC="$CC" CFLAGS="$CFLAGS" ./configure --static --prefix=/usr
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR" INCLUDEDIR=/usr/include LIBDIR=/usr/lib
  find "$PKGDIR" -name '*.la' -delete
size_budget_kb: 512
EOF

# --- libpng 1.6.44 r1 ---
cat > "$P/libpng/PKG.yml" <<'EOF'
name: libpng
version: 1.6.44
release: 1
desc: PNG library (static, for bl-fbv and X stack)
license: PNG-2.0
arch: [armv4t, armv5te, armv6]
source: https://download.sourceforge.net/libpng/libpng-1.6.44.tar.gz
sha256: 8c25a7792099a0089fa1cc76c94260d0bb3f1ec52b93671b572f8bb61577b732
depends: [zlib]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" CPPFLAGS="-I$OVERLAY/usr/include"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
  find "$PKGDIR" -name '*.la' -delete
  sed -i -e 's|^Libs: \(.*\)$|Libs: \1 -lz|' $(find "$PKGDIR" -name "*.pc")
size_budget_kb: 1024
EOF

# --- libjpeg 9e r1 (IJG; turbo is CMake-only, no ARM SIMD benefit here) ---
cat > "$P/libjpeg/PKG.yml" <<'EOF'
name: libjpeg
version: 9e
release: 1
desc: JPEG library, Independent JPEG Group (static, autotools)
license: BSD-3-Clause
arch: [armv4t, armv5te, armv6]
source: https://www.ijg.org/files/jpegsrc.v9e.tar.gz
sha256: 4077d6a6a75aeb01884f708919d25934c93305e49f7e3f36db9129320e6f4f3d
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-shared --enable-static CC="$CC" CFLAGS="$CFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  make install DESTDIR="$PKGDIR"
size_budget_kb: 2048
EOF

# --- dropbear 2024.84 r2 (static; LDFLAGS append, STATIC= var is a no-op) ---
cat > "$P/dropbear/PKG.yml" <<'EOF'
name: dropbear
version: 2024.84
release: 4
desc: SSH server/client + boot-time daemon hook (static)
license: MIT
arch: [armv4t, armv5te, armv6]
source: https://matt.ucc.asn.au/dropbear/releases/dropbear-2024.84.tar.bz2
sha256: 16e22b66b333d6b7e504c43679d04ed6ca30f2838db40a21f935c850dfc01009
depends: [zlib]
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-pam --disable-utmp --disable-wtmp --disable-lastlog --with-zlib="$OVERLAY/usr" CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) PROGRAMS="dropbear dbclient dropbearkey scp" LDFLAGS="$LDFLAGS -static"
package: |
  install -Dm755 dropbear "$PKGDIR/usr/sbin/dropbear"
  install -Dm755 dbclient "$PKGDIR/usr/bin/dbclient"
  install -Dm755 dropbearkey "$PKGDIR/usr/bin/dropbearkey"
  install -Dm755 scp "$PKGDIR/usr/bin/scp"
  install -Dm755 "$PKGFILES/30-dropbear.sh" "$PKGDIR/etc/rc.local.d/30-dropbear.sh"
size_budget_kb: 2048
EOF

cat > "$P/dropbear/files/30-dropbear.sh" <<'EOF'
#!/bin/sh
# rc.local.d hook from dropbear: SSH daemon for usb0 access.
# -R generates host keys on first boot (needs /dev/urandom: bl-init
# creates it statically). Root password is "toor" (dev default;
# change it); authorized_keys is also seeded
# at image build time (see mkrootfs.sh SSH_PUBKEY); password is locked.
# Diagnostics go to /var/log/dropbear-boot.log (PERSISTENT on SD) as well
# as /tmp — headless boots are debugged via host SD mount.
LOG=/var/log/dropbear-boot.log
mkdir -p /etc/dropbear /var/log
{
	echo "--- $(date -u 2>/dev/null || echo boot) ---"
	ls -la /root/.ssh/ 2>&1
	head -c 120 /root/.ssh/authorized_keys 2>&1; echo
} >> "$LOG" 2>&1
mkdir -p /etc/dropbear
if dropbear -R -p 22 >> "$LOG" 2>&1; then
	echo "dropbear: listening on :22" > /tmp/dropbear.status
	echo "listening on :22" >> "$LOG"
else
	echo "dropbear: failed to start" > /tmp/dropbear.status
	echo "FAILED to start" >> "$LOG"
fi
EOF
chmod +x "$P/dropbear/files/30-dropbear.sh"

# --- e2fsprogs 1.47.1 r2 (tools + libuuid static for fontconfig) ---
cat > "$P/e2fsprogs/PKG.yml" <<'EOF'
name: e2fsprogs
version: 1.47.1
release: 2
desc: ext2/3/4 filesystem tools + libuuid for fontconfig (static world)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://mirrors.edge.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.1/e2fsprogs-1.47.1.tar.xz
sha256: 5a33dc047fd47284bca4bb10c13cfe7896377ae3d01cb81a05d406025d99e0d1
depends: []
makedepends: []
build: |
  ./configure --host=arm-linux-musleabi --prefix=/usr --disable-debugfs --disable-imager --disable-resizer --disable-e2initrd-helper --disable-fuse2fs --disable-lto CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
package: |
  for t in e2fsck mke2fs fsck blkid tune2fs dumpe2fs logsave; do
    f="$(find . -name "$t" -type f -executable | head -n1)"
    [ -n "$f" ] && install -Dm755 "$f" "$PKGDIR/sbin/$t"
  done
  mkdir -p "$PKGDIR/sbin"
  ln -sf mke2fs "$PKGDIR/sbin/mkfs.ext2"
  ln -sf mke2fs "$PKGDIR/sbin/mkfs.ext3"
  ln -sf mke2fs "$PKGDIR/sbin/mkfs.ext4"
  make install-libs DESTDIR="$PKGDIR" >/dev/null 2>&1 || true
  find "$PKGDIR" -name '*.so*' -delete
  find "$PKGDIR" -name '*.la' -delete
  true
size_budget_kb: 4096
EOF
echo "phase2 libs ok"

# --- wpa-supplicant 2.11 r1 (WEXT-only, internal crypto, no openssl) ---
cat > "$P/wpa-supplicant/PKG.yml" <<'EOF'
name: wpa-supplicant
version: 2.11
release: 1
desc: WPA/WPA2 supplicant, WEXT driver, internal crypto (no openssl)
license: BSD-3-Clause
arch: [armv4t, armv5te, armv6]
source: https://w1.fi/releases/wpa_supplicant-2.11.tar.gz
sha256: 912ea06f74e30a8e36fbb68064d6cdff218d8d591db0fc5d75dee6c81ac7fc0a
depends: []
makedepends: []
build: |
  cd wpa_supplicant
  cp defconfig .config
  sed -i -e 's/^CONFIG_TLS=openssl/CONFIG_TLS=internal/' -e 's/^CONFIG_TLSV11=y/# CONFIG_TLSV11 is not set/' .config
  sed -i -e 's|^CONFIG_EAP_.*=y|# disabled for blmobile (PSK/open only)|' .config
  sed -i -e 's/^CONFIG_WPS=y/# CONFIG_WPS is not set/' -e 's/^CONFIG_P2P=y/# CONFIG_P2P is not set/' -e 's/^CONFIG_HS20=y/# CONFIG_HS20 is not set/' -e 's/^CONFIG_WIFI_DISPLAY=y/# CONFIG_WIFI_DISPLAY is not set/' -e 's/^CONFIG_INTERWORKING=y/# CONFIG_INTERWORKING is not set/' -e 's/^CONFIG_DPP=y/# CONFIG_DPP is not set/' -e 's/^CONFIG_MACSEC=y/# CONFIG_MACSEC is not set/' -e 's/^CONFIG_SAE=y/# CONFIG_SAE is not set/' -e 's/^CONFIG_AP=y/# CONFIG_AP is not set/' -e 's/^CONFIG_DRIVER_MACSEC_LINUX=y/# CONFIG_DRIVER_MACSEC_LINUX is not set/' -e 's/^CONFIG_DRIVER_NL80211=y/# CONFIG_DRIVER_NL80211 is not set/' -e 's/^CONFIG_CTRL_IFACE_DBUS_NEW=y/# CONFIG_CTRL_IFACE_DBUS_NEW is not set/' -e 's/^CONFIG_CTRL_IFACE_DBUS=y/# CONFIG_CTRL_IFACE_DBUS is not set/' .config
  grep -q '^CONFIG_DRIVER_WEXT=y' .config || echo 'CONFIG_DRIVER_WEXT=y' >> .config
  grep -q '^CONFIG_TLS=internal' .config || echo 'CONFIG_TLS=internal' >> .config
  grep -q '^CONFIG_INTERNAL_LIBTOMMATH=y' .config || echo 'CONFIG_INTERNAL_LIBTOMMATH=y' >> .config
  # NOTE: no CFLAGS=/LDFLAGS= on the command line — this Makefile uses
  # += for its own -I flags, which command-line assignment would clobber.
  # EXTRA_CFLAGS appends; env CC/LDFLAGS apply cleanly.
  make -j$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1) CC="$CC" EXTRA_CFLAGS="$CFLAGS" BINDIR=/usr/sbin
package: |
  install -Dm755 wpa_supplicant/wpa_supplicant "$PKGDIR/usr/sbin/wpa_supplicant"
  install -Dm755 wpa_supplicant/wpa_cli "$PKGDIR/usr/sbin/wpa_cli"
  install -Dm755 wpa_supplicant/wpa_passphrase "$PKGDIR/usr/bin/wpa_passphrase"
size_budget_kb: 2048
EOF

# --- wireless-tools 30.pre9 r1 ---
cat > "$P/wireless-tools/PKG.yml" <<'EOF'
name: wireless-tools
version: 30.pre9
release: 1
desc: iwconfig/iwlist WEXT tools (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://hewlettpackard.github.io/wireless-tools/wireless_tools.30.pre9.tar.gz
sha256: abd9c5c98abf1fdd11892ac2f8a56737544fe101e1be27c6241a564948f34c63
depends: []
makedepends: []
build: |
  sed -i 's/^CC = .*/CC = $(CROSS_COMPILE)gcc/' Makefile 2>/dev/null || true
  make CC="$CC" CFLAGS="$CFLAGS" PREFIX=/usr
package: |
  for t in iwconfig iwevent iwlist iwpriv iwspy ifrename; do
    [ -f "$t" ] && install -Dm755 "$t" "$PKGDIR/usr/sbin/$t"
  done
  true
size_budget_kb: 512
EOF

# --- linux-firmware 20240909 r1 (curated wifi subset for the boards) ---
mkdir -p "$P/linux-firmware"
cat > "$P/linux-firmware/PKG.yml" <<'EOF'
name: linux-firmware
version: 20240909
release: 1
desc: Curated wifi firmware subset (wl1251/bcm4329/libertas) + licences
license: Firmware-redist (see LICENCE.wl1251/broadcom_bcm43xx/Marvell)
arch: [armv4t, armv5te, armv6]
source: https://cdn.kernel.org/pub/linux/kernel/firmware/linux-firmware-20240909.tar.gz
sha256: ec24fe121777b61b6d871ed075d1e548c458ea3fe0671019597320cb839228e7
depends: []
makedepends: []
build: |
  # Full 586 MB tarball is the only pinned distribution form; only the
  # board-relevant subset below is staged. Fail early if layout drifts.
  ls ti-connectivity/wl1251-fw.bin brcm/brcmfmac4329-sdio.bin brcm/bcm4329-fullmac-4.bin
  ls libertas/sd8686_v9.bin libertas/sd8686_v9_helper.bin
  ls WHENCE LICENCE.wl1251 LICENCE.broadcom_bcm43xx LICENCE.Marvell
package: |
  mkdir -p "$PKGDIR/lib/firmware/ti-connectivity" "$PKGDIR/lib/firmware/brcm" "$PKGDIR/lib/firmware/libertas" "$PKGDIR/usr/share/doc/linux-firmware"
  # htc-dream (TI wl1251) and htc-hd2 (BCM4329) bring-up firmware.
  # Per-device NVS/calibration (*-nvs.bin, brcm .txt) is NEVER shipped
  # here (bin/SPEC.md rule 4): extract from the live device at bring-up.
  cp ti-connectivity/wl1251-fw.bin "$PKGDIR/lib/firmware/ti-connectivity/"
  cp brcm/brcmfmac4329-sdio.bin brcm/bcm4329-fullmac-4.bin "$PKGDIR/lib/firmware/brcm/"
  cp libertas/sd8686_v9.bin libertas/sd8686_v9_helper.bin libertas/lbtf_sdio.bin libertas/usb8388_v9.bin "$PKGDIR/lib/firmware/libertas/"
  cp WHENCE LICENCE.wl1251 LICENCE.broadcom_bcm43xx LICENCE.Marvell "$PKGDIR/usr/share/doc/linux-firmware/"
size_budget_kb: 4096
EOF

# --- ca-certificates (Mozilla bundle, plain-file source) ---
cat > "$P/ca-certificates/PKG.yml" <<'EOF'
name: ca-certificates
version: 20260921
release: 1
desc: Mozilla CA bundle for HTTPS (wget, package repos)
license: MPL-2.0
arch: [any]
source: https://curl.se/ca/cacert.pem
sha256: f66dff1bdf8f96060b8177976f8b7d9254bc89bc4db933d769f7384d28480bc9
depends: []
makedepends: []
build: |
  cp upstream cacert.pem
  grep -q "BEGIN CERTIFICATE" cacert.pem
package: |
  install -Dm644 cacert.pem "$PKGDIR/etc/ssl/certs/ca-certificates.crt"
size_budget_kb: 512
EOF

# --- bl-usbnet 0.1.0 r1 ---
cat > "$P/bl-usbnet/PKG.yml" <<'EOF'
name: bl-usbnet
version: 0.1.0
release: 2
desc: USB gadget networking hook (g_ether + usb0 for SSH)
license: MIT
arch: [any]
source: local
sha256: skip
depends: [busybox]
makedepends: []
build: |
  true
package: |
  install -Dm755 20-usbnet.sh "$PKGDIR/etc/rc.local.d/20-usbnet.sh"
  install -Dm644 interfaces "$PKGDIR/etc/network/interfaces"
size_budget_kb: 16
EOF

cat > "$P/bl-usbnet/files/20-usbnet.sh" <<'EOF'
#!/bin/sh
# rc.local.d hook from bl-usbnet: USB gadget networking for SSH access.
# Loads g_ether (a module both in the old 2.6.29 trout fragment policy
# and in the vendored 2.6.32 GALOULA modules) and raises usb0 (192.168.0.202, full-lenny convention
# so existing host scripts keep working). Result to /tmp/usbnet.status.
if ! modprobe g_ether 2>/dev/null; then
	echo "usbnet: no g_ether module" > /tmp/usbnet.status
	exit 0
fi
i=0
while [ "$i" -lt 10 ]; do
	ip link show usb0 >/dev/null 2>&1 && break
	sleep 1
	i=$((i + 1))
done
ifup usb0 2>/dev/null || {
	ip addr add 192.168.0.202/24 dev usb0 2>/dev/null
	ip link set usb0 up 2>/dev/null
}
# Internet via host (see buildctl enable-internet): default route out usb0
# to the host (.200) + public DNS. Harmless when the host shares nothing.
ip route replace default via 192.168.0.200 dev usb0 2>/dev/null || \
	ip route add default via 192.168.0.200 dev usb0 2>/dev/null || true
if [ ! -s /etc/resolv.conf ]; then
	echo "nameserver 9.9.9.9" > /etc/resolv.conf
fi
echo "usbnet: $(ip -o addr show usb0 2>/dev/null | head -n1)" > /tmp/usbnet.status
EOF
chmod +x "$P/bl-usbnet/files/20-usbnet.sh"

cat > "$P/bl-usbnet/files/interfaces" <<'EOF'
auto lo
iface lo inet loopback

# USB gadget Ethernet (g_ether): host .200, phone .202
auto usb0
iface usb0 inet static
	address 192.168.0.202
	netmask 255.255.255.0
EOF
echo "phase2 rest ok"

# --- bpm 1.0.0 r1 (build-time copy from the external symlink; never vendored) ---
mkdir -p "$P/bpm/files"
printf 'http://192.168.0.200:8000\n' > "$P/bpm/files/repo"
cat > "$P/bpm/PKG.yml" <<'PKGEOF'
name: bpm
version: 1.0.0
release: 1
desc: Balloon package manager (shell + busybox wget; tracks external repo at build time)
license: MIT
arch: [any]
source: local
sha256: skip
depends: [busybox]
makedepends: []
build: |
  [ -f "$BLROOT/bpm/bpm" ] || { echo "bpm: $BLROOT/bpm/bpm missing (symlink the bpm project at repo root)" >&2; exit 1; }
  cp "$BLROOT/bpm/bpm" ./bpm
  sh -n ./bpm
  grep -q "getarch" ./bpm || { echo "bpm: copied file is not the bpm script" >&2; exit 1; }
package: |
  install -Dm755 bpm "$PKGDIR/usr/bin/bpm"
  install -Dm644 "$PKGFILES/repo" "$PKGDIR/usr/share/bpm/config/repo"
size_budget_kb: 256
PKGEOF
echo "bpm recipe ok"

# --- vital 1.0.0 r1 (metapackage: bpm entry for the base set itself) ---
# Every package on the device has a bpm entry; without this recipe the
# base set would be invisible to `bpm list`. depends: mirrors the README
# manifest (musl excluded: arch-gated, would mistrack on armv6).
cat > "$P/vital/files/manifest" <<'EOF'
# vital base set — installed by the vital metapackage (packages/vital).
# One package per line; mirrored in that recipe's depends:.
busybox
bl-init
bl-keymaps
ca-certificates
EOF
cat > "$P/vital/PKG.yml" <<'EOF'
name: vital
version: 1.0.0
release: 1
desc: Base-set metapackage (bpm entry for the minimal bootable set)
license: MIT
arch: [any]
source: local
sha256: skip
depends: [busybox, bl-init, bl-keymaps, ca-certificates]
makedepends: []
build: |
  # Metapackage: no compilation. The payload is the base-set manifest
  # (mirrors packages/vital/README); musl is deliberately NOT a dep —
  # it is arch-gated (armv4t/armv5te only) and would mistrack on armv6.
  cp "$PKGFILES/manifest" ./manifest
  grep -q busybox ./manifest
package: |
  install -Dm644 manifest "$PKGDIR/usr/share/vital/manifest"
size_budget_kb: 64
EOF
echo "vital recipe ok"

# --- memtester 4.5.1 r1 (RAM triage; djb conf-cc/conf-ld, not make vars) ---
mkdir -p "$P/memtester"
cat > "$P/memtester/PKG.yml" <<'PKGEOF'
name: memtester
version: 4.5.1
release: 1
desc: RAM tester for flaky-hardware triage (static)
license: GPL-2.0
arch: [armv4t, armv5te, armv6]
source: https://pyropus.ca/software/memtester/old-versions/memtester-4.5.1.tar.gz
sha256: 1c5fc2382576c084b314cfd334d127a66c20bd63892cac9f445bc1d8b4ca5a47
depends: []
makedepends: []
build: |
  # djb-style: compiler comes from conf-cc/conf-ld, not make variables.
  # (Host gcc 16 defaults to C23, where int (*fp)() means zero args.)
  echo "$CC $CFLAGS" > conf-cc
  echo "$CC $LDFLAGS -static" > conf-ld
  make
  "$STRIP" memtester
package: |
  install -Dm755 memtester "$PKGDIR/usr/bin/memtester"
size_budget_kb: 256
PKGEOF
echo "memtester recipe ok"
