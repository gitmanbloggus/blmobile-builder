#!/bin/sh
# bootstrap/00-layout.sh — recreate the blmobile tree skeleton.
# Usage: sh bootstrap/00-layout.sh [BLROOT]  (default: repo root)
# Safe to re-run (mkdir -p only).
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
mkdir -p "$root/bin" "$root/board" "$root/builder" "$root/drv" \
	"$root/packages" "$root/toolchain" "$root/bootstrap" "$root/out"
echo "layout ok: $root"
