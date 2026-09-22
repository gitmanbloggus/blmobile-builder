#!/bin/sh
# toolchain/headers.sh — install kernel headers for a pinned kernel ref. POSIX sh.
# Usage: headers.sh --ref <kernel-id> --out <dir>
# Consumed by packages/* builds via SYSROOT overlay or --with-headers.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"

ref=""; out=""
while [ $# -gt 0 ]; do
	case "$1" in
		--ref) ref="$2"; shift 2 ;;
		--out) out="$2"; shift 2 ;;
		*) echo "usage: headers.sh --ref <id> --out <dir>" >&2; exit 1 ;;
	esac
done
[ -n "$ref" ] && [ -n "$out" ] || { echo "usage: headers.sh --ref <id> --out <dir>" >&2; exit 1; }

src="${KERNEL_SRC:-$root/toolchain/src/$ref}"
[ -d "$src" ] || { echo "headers.sh: no tree at $src (run toolchain/fetch.sh --ref $ref)" >&2; exit 1; }
command -v "${CROSS_COMPILE:-}gcc" >/dev/null 2>&1 || echo "headers.sh: WARNING: CROSS_COMPILE gcc not found, trying native" >&2

mkdir -p "$out"
make -C "$src" ARCH=arm ${CROSS_COMPILE:+CROSS_COMPILE="$CROSS_COMPILE"} \
	headers_check headers_install INSTALL_HDR_PATH="$out" >/dev/null
echo "headers: $ref -> $out/include"
