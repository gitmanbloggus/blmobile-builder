#!/bin/sh
# toolchain/env.sh — resolve Pins to exports. POSIX sh.
# Usage: eval "$(toolchain/env.sh --arch <armv4t|armv5te|armv6> [--board <codename>])"
# Tiers: armv4t (ARM7TDMI) < armv5te (ARM9) < armv6 (ARM11, highest/preferred).
# Sets: ARCH CROSS_COMPILE KERNEL_CROSS CC STRIP CFLAGS SYSROOT TOOLCHAIN
#       KERNEL_SRC KERNEL_REF REPO_ARCH BPM_ARCH
# Exits non-zero on unknown arch. Missing toolchain dirs warn (build fails later, not here).
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
yml="$root/toolchain/toolchains.yml"
kref="$root/toolchain/kernel-refs.yml"

arch=""; board=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) arch="$2"; shift 2 ;;
		--board) board="$2"; shift 2 ;;
		*) echo "usage: env.sh --arch <armv4t|armv5te|armv6> [--board <codename>]" >&2; exit 1 ;;
	esac
done
[ -n "$arch" ] || { echo "env.sh: --arch required" >&2; exit 1; }

# arch -> toolchain name + bpm repo arch (mirrors bpm getarch mapping)
case "$arch" in
	armv4t)  tc=gcc-4.9-musl-armv4t;      repoch=arm32l ;;
	armv5te) tc=gcc-4.9-musl-armv5te;     repoch=arm32l ;;
	# armv6 shared/dynamic packages must match the device musl 1.1.24 ABI;
	# gcc-13-musl-armv6 (musl 1.2.5) is for static-only builds.
	armv6)   tc=gcc-13-musl1124-armv6;     repoch=arm32 ;;
	*) echo "env.sh: unknown arch $arch (want armv4t|armv5te|armv6)" >&2; exit 1 ;;
esac

# tc -> target triplet + cflags (kept in sync with toolchains.yml)
case "$tc" in
	gcc-4.9-musl-armv4t)     target=arm-linux-musleabi;  cflags="-Os -march=armv4t -msoft-float -marm -mthumb-interwork" ;;
	gcc-4.9-musl-armv5te)    target=arm-linux-musleabi;  cflags="-Os -march=armv5te -mtune=arm926ej-s -msoft-float -marm" ;;
	gcc-13-musl-armv6)       target=arm-linux-musleabi;  cflags="-Os -march=armv6 -mfloat-abi=soft -marm" ;;
	gcc-13-musl1124-armv6)   target=arm-linux-musleabi;  cflags="-Os -march=armv6 -mfloat-abi=soft -marm" ;;
	gcc-4.4-arm-linux-gnueabi) target=arm-linux-gnueabi; cflags="-Os -march=armv6 -msoft-float -marm" ;;
esac

prefix="$root/toolchain/prefix/$tc"
cross="$prefix/bin/$target-"
sysroot="$prefix/$target"
[ -d "$prefix" ] || echo "env.sh: WARNING: $prefix missing (run toolchain/fetch.sh)" >&2

# kernel cross: trout (2.6.29) kernels need period arm-eabi-4.3.1.
# leo (2.6.32) builds with the armv6 userland cross (gcc 4.4), so it
# intentionally keeps the default kcross below.
kcross="$cross"
kref_id=""
if [ -n "$board" ] && [ -f "$root/board/$board/device.yml" ]; then
	kref_id="$(sed -n 's/^  ref: //p' "$root/board/$board/device.yml" | head -n1)"
fi
case "$kref_id" in
	trout-2.6.32-shr) kcross="$root/toolchain/prefix/gcc-4.8.5-nolibc-arm/gcc-4.8.5-nolibc/arm-linux-gnueabi/bin/arm-linux-gnueabi-"
		[ -x "${kcross}gcc" ] || echo "env.sh: WARNING: SHR kernel toolchain missing (run toolchain/fetch.sh --toolchains)" >&2 ;;
	trout-*) kcross="$root/toolchain/prefix/gcc-4.3.1-arm-eabi/bin/arm-eabi-"
		[ -x "${kcross}gcc" ] || echo "env.sh: WARNING: trout kernel toolchain missing" >&2 ;;
	versatile-2.6.32)
		if [ "$arch" = "armv6" ]; then
			kcross="$root/toolchain/prefix/gcc-4.8.5-nolibc-arm/gcc-4.8.5-nolibc/arm-linux-gnueabi/bin/arm-linux-gnueabi-"
			[ -x "${kcross}gcc" ] || echo "env.sh: WARNING: ARMv6 kernel toolchain missing (run toolchain/fetch.sh --toolchains)" >&2
		fi ;;
esac
ksrc=""
if [ -n "$kref_id" ] && [ -d "$root/toolchain/src/$kref_id" ]; then
	ksrc="$root/toolchain/src/$kref_id"
fi
if [ -n "${KERNEL_SRC:-}" ]; then ksrc="$KERNEL_SRC"; fi

printf 'ARCH=arm\n'
printf 'TOOLCHAIN=%s\n' "$tc"
printf 'CROSS_COMPILE=%s\n' "$cross"
printf 'KERNEL_CROSS=%s\n' "$kcross"
printf 'CC=%sgcc\n' "$cross"
printf 'STRIP=%sstrip\n' "$cross"
printf 'CFLAGS=%s\n' "'$cflags'"
printf 'SYSROOT=%s\n' "$sysroot"
printf 'KERNEL_SRC=%s\n' "'$ksrc'"
printf 'KERNEL_REF=%s\n' "$kref_id"
printf 'REPO_ARCH=%s\n' "$repoch"
printf 'BPM_ARCH=%s\n' "$repoch"
printf 'export ARCH TOOLCHAIN CROSS_COMPILE KERNEL_CROSS CC STRIP CFLAGS SYSROOT KERNEL_SRC KERNEL_REF REPO_ARCH BPM_ARCH\n'
