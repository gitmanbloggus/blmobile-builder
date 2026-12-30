#!/bin/sh
# packages/build.sh — build PKG.yml recipes into a bpm repo. POSIX sh.
# Usage: build.sh [--arch <armv4t|armv5te|armv6>] [--repo <dir>] [--dry-run] [--reuse] <pkg...>
#        build.sh [--arch ...] vital            # build packages/vital set
#        --reuse: for dependencies not named on the command line, unpack the
#                 matching packed package from the repo into the staging
#                 overlay instead of rebuilding it from source.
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

arch="armv5te"; repo="$root/packages/repo"; dry=0; reuse=0
pkgs=""; cc_ov=""; cflags_ov=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) arch="$2"; shift 2 ;;
		--repo) repo="$2"; shift 2 ;;
		--cc) cc_ov="$2"; shift 2 ;;
		--cflags) cflags_ov="$2"; shift 2 ;;
		--dry-run) dry=1; shift ;;
		--reuse) reuse=1; shift ;;
		-*) echo "usage: build.sh [--arch A] [--repo D] [--cc CC] [--cflags FLAGS] [--reuse] [--dry-run] <pkg...|vital>" >&2; exit 1 ;;
		*) pkgs="$pkgs $1"; shift ;;
	esac
done
[ -n "$pkgs" ] || { echo "usage: build.sh [--arch A] [--repo D] [--reuse] <pkg...|vital>" >&2; exit 1; }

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
reqpkgs=" $pkgs "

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
# autoconf's AC_CHECK_HEADER preprocesses with "$CPP $CPPFLAGS" and never
# consults CFLAGS, so an overlay -I in CFLAGS alone leaves header checks
# blind: the matching lib link-test passes (LDFLAGS is set) and the header
# test then fails, which is how a dep that IS installed looks missing.
# gdk-pixbuf's jpeg check failed exactly this way.
CPPFLAGS="${CPPFLAGS:-} -I$overlay/usr/include"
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
export CC CFLAGS CPPFLAGS LDFLAGS OVERLAY="$overlay"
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

	# --reuse: dependencies already packed in the target repo at this exact
	# version are unpacked into the overlay instead of rebuilt from source.
	# Explicitly requested packages are always rebuilt (so recipe edits
	# with an unchanged version are not masked by a stale repo entry).
	if [ "$reuse" -eq 1 ] && [ "$dry" -eq 0 ]; then
		case "$reqpkgs" in
			*" $p "*) : ;;
			*)
				rpkg="$repo/bpm-$BPM_ARCH/$name"
				if [ -f "$rpkg/data.tar" ] && [ "$(cat "$rpkg/version" 2>/dev/null)" = "$bpmver" ]; then
					echo "-- reuse $name $bpmver (already in repo)"
					tar -xf "$rpkg/data.tar" -C "$overlay" || return 1
					return 0
				fi
				;;
		esac
	fi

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
	save_cppflags="$CPPFLAGS"
	save_pcp="$PKG_CONFIG_PATH"; save_pcs="$PKG_CONFIG_SYSROOT_DIR"; save_pcl="$PKG_CONFIG_LIBDIR"
	if [ "$ishost" = "true" ]; then
		CC="cc"; CFLAGS="-O2"; CPPFLAGS=""; LDFLAGS=""; export CC CFLAGS CPPFLAGS LDFLAGS
		# host builds must not see the cross pkg-config sysroot
		unset PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR
		export PKGDIR="$root/toolchain/host" SRC="$pw/src"
	else
		export PKGDIR="$pw/stage" SRC="$pw/src"
	fi

	# source: URL | git+URL (with rev:) | local (files/) | toolchain (sysroot)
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
		git+*)
			# Pinned git checkout, for first-party repos that publish no
			# release tarball. GitHub's /archive/ and codeload endpoints are
			# not reachable from every network (they 404 here while release
			# assets fetch fine), so a tarball URL is not an option for those.
			# rev: is required and must be a full commit sha -- a branch name
			# would make the build unreproducible, which is the whole point of
			# the sha256 pins everywhere else.
			url="${src#git+}"
			rev="$(pkg_get rev "$yml")"
			case "$rev" in
				????????????????????????????????????????) : ;;
				*) echo "build.sh: $p git source needs rev: <40-char sha>" >&2; return 1 ;;
			esac
			git clone -q "$url" "$pw/gitsrc" || { echo "build.sh: clone failed $url" >&2; return 1; }
			git -C "$pw/gitsrc" checkout -q "$rev" || { echo "build.sh: rev $rev not in $url" >&2; return 1; }
			(cd "$pw/gitsrc" && tar -cf - --exclude=.git .) | tar -xf - -C "$pw/src" || return 1
			rm -rf "$pw/gitsrc"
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
	CPPFLAGS="$save_cppflags"
	PKG_CONFIG_PATH="$save_pcp"; PKG_CONFIG_SYSROOT_DIR="$save_pcs"; PKG_CONFIG_LIBDIR="$save_pcl"
	export CC CFLAGS CPPFLAGS LDFLAGS PKG_CONFIG_PATH PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR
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
	# merge staging into the shared overlay for dependents.
	# --remove-destination: several packages install static libs read-only
	# (e2fsprogs ships its .a files mode 444), and plain cp does not unlink
	# an existing target first, so re-copying one into an already-populated
	# overlay fails with EACCES. That failure propagates to fail=1 and
	# silently skips the indexer at the end of the run, so every package in
	# the batch builds correctly and none of them get published.
	cp -r --remove-destination "$pw/stage/." "$overlay/"
}

fail=0
for p in $order; do build_one "$p" || fail=1; done
[ "$fail" -ne 0 ] && exit 1

if [ "$dry" -eq 0 ]; then
	sh "$bpm_index" "$tarm" "$repo" "$BPM_ARCH"
	echo "repo: $repo/bpm-$BPM_ARCH/"
fi
