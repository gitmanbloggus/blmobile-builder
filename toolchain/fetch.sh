#!/bin/sh
# toolchain/fetch.sh — fetch pinned kernel trees + period toolchains. POSIX sh.
# Usage: fetch.sh [--kernels] [--toolchains] [--ref <kernel-id>]
# Layout out: toolchain/src/<kernel-id>/, toolchain/prefix/<toolchain-name>/
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
kref="$root/toolchain/kernel-refs.yml"

do_kernels=0; do_tcs=0; only_ref=""
while [ $# -gt 0 ]; do
	case "$1" in
		--kernels) do_kernels=1; shift ;;
		--toolchains) do_tcs=1; shift ;;
		--ref) only_ref="$2"; shift 2 ;;
		*) echo "usage: fetch.sh [--kernels] [--toolchains] [--ref <id>]" >&2; exit 1 ;;
	esac
done
if [ "$do_kernels" -eq 0 ] && [ "$do_tcs" -eq 0 ]; then do_kernels=1; do_tcs=1; fi

# yml paragraphs: id/repo/branch/tag_or_sha
fetch_kernel() {
	id="$1"; repo="$2"; branch="$3"; sha="$4"
	dest="$root/toolchain/src/$id"
	if [ -d "$dest/.git" ]; then
		echo "-- $id exists, fetching..."
		git -C "$dest" fetch origin ${branch:-} 2>&1 | tail -1
	else
		echo "-- cloning $repo -> $dest"
		mkdir -p "$root/toolchain/src"
		if [ -n "$branch" ]; then
			git clone --branch "$branch" --depth 1 "$repo" "$dest"
		else
			git clone --depth 1 "$repo" "$dest"
		fi
	fi
	if [ -n "$sha" ]; then
		if git -C "$dest" cat-file -e "$sha" 2>/dev/null; then
			git -C "$dest" checkout -q "$sha"
		else
			echo "WARNING: pin $sha not in shallow clone of $id (use --full handling or unshallow)" >&2
		fi
	fi
	echo "ok: $id @ $(git -C "$dest" rev-parse --short HEAD)"
}

if [ "$do_kernels" -eq 1 ]; then
	awk -v only="$only_ref" '
		function emit() { if (id != "" && (only == "" || only == id)) print id "|" repo "|" (has_b ? branch : "") "|" (has_s ? sha : "") }
		/^  - id: / { emit(); id=$3; repo=""; branch=""; sha=""; has_b=0; has_s=0 }
		/^    repo: / { repo=$2 }
		/^    branch: / { branch=$2; has_b=1 }
		/^    tag_or_sha: / { sha=$2; has_s=1 }
		/^$/ { emit(); id=""; repo=""; branch=""; sha=""; has_b=0; has_s=0 }
		END { emit() }
	' "$kref" | while IFS='|' read -r id repo branch sha; do
		[ -n "$id" ] || continue
		if [ -z "$repo" ]; then
			echo "-- $id is prebuilt (vendored, nothing to fetch)"
			continue
		fi
		fetch_kernel "$id" "$repo" "$branch" "$sha"
	done
fi

if [ "$do_tcs" -eq 1 ]; then
	# SHR trout kernel toolchain: kernel.org crosstool 4.8.5 tarball.
	td="$root/toolchain/prefix/gcc-4.8.5-nolibc-arm"
	tc_url="https://mirrors.edge.kernel.org/pub/tools/crosstool/files/bin/x86_64/4.8.5/x86_64-gcc-4.8.5-nolibc-arm-linux-gnueabi.tar.xz"
	tc_sha="081872a01875ebec7f9d5e5938ddcd94baa8e24a773fd2f45fdec755d881f35e"
	if [ -x "$td/gcc-4.8.5-nolibc/arm-linux-gnueabi/bin/arm-linux-gnueabi-gcc" ]; then
		echo "-- gcc-4.8.5-nolibc-arm present"
	else
		echo "-- fetching SHR kernel toolchain -> $td"
		mkdir -p "$td"
		tmp="$td/toolchain.tar.xz"
		curl -sL --max-time 600 -o "$tmp" "$tc_url" || { echo "fetch.sh: download failed" >&2; exit 1; }
		got="$(sha256sum "$tmp" | awk '{print $1}')"
		[ "$got" = "$tc_sha" ] || { echo "fetch.sh: SHA256 MISMATCH toolchain" >&2; exit 1; }
		tar -xf "$tmp" -C "$td" && rm -f "$tmp"
		"$td/gcc-4.8.5-nolibc/arm-linux-gnueabi/bin/arm-linux-gnueabi-gcc" --version | head -n1
	fi
	# trout kernel toolchain: AOSP prebuilt donut-release, 32-bit x86 binaries
	td="$root/toolchain/prefix/gcc-4.3.1-arm-eabi"
	if [ -x "$td/bin/arm-eabi-gcc" ]; then
		echo "-- gcc-4.3.1-arm-eabi present"
	else
		echo "-- cloning AOSP prebuilt arm-eabi-4.3.1 -> $td"
		mkdir -p "$root/toolchain/prefix"
		if [ ! -d "$td/.git" ]; then
			git clone --branch donut-release --depth 1 --filter=blob:none --sparse \
				https://android.googlesource.com/platform/prebuilt "$td"
		fi
		git -C "$td" sparse-checkout set linux-x86/toolchain/arm-eabi-4.3.1
		sub="$td/linux-x86/toolchain/arm-eabi-4.3.1/bin/arm-eabi-gcc"
		[ -x "$sub" ] || { echo "fetch.sh: $sub missing after sparse checkout" >&2; exit 1; }
		mkdir -p "$td/bin"
		for f in "$td"/linux-x86/toolchain/arm-eabi-4.3.1/bin/*; do
			ln -sfn "$f" "$td/bin/$(basename "$f")"
		done
		"$td/bin/arm-eabi-gcc" --version | head -n1
	fi
	cat >&2 <<'EOF2'
-- musl toolchains (gcc-4.9-musl-armv4t / armv5te) are NOT auto-fetched.
   Build one per target with musl-cross-make (GCC=4.9.4, MUSL=1.1.24) or
   crosstool-NG, then drop it at toolchain/prefix/<name>/ so that
   bin/<target>-gcc exists. See toolchain/toolchains.yml.
EOF2
fi
