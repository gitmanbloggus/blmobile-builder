#!/bin/sh
# bootstrap/11-toolchain-scripts.sh — env.sh, fetch.sh, headers.sh + SPEC.
# Usage: sh bootstrap/11-toolchain-scripts.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"

cat > "$root/toolchain/SPEC.md" <<'EOF'
# `toolchain/` — Toolchain + Kernel Refs

Pinned cross-compiler and downstream kernel pointers. No source vendored here, only refs + configs.

## Layout

```text
toolchain/
  SPEC.md
  toolchains.yml     # compiler pins
  kernel-refs.yml    # kernel git refs (required)
  configs/<soc>.config  # shared defconfig fragments
  env.sh             # eval "$(toolchain/env.sh --arch A [--board B])" -> ARCH/CC/CFLAGS/SYSROOT/KERNEL_*/REPO_ARCH
  fetch.sh           # clone kernel refs -> src/<id>/; fetch trout prebuilt; musl toolchains documented, not fetched
  build-toolchain.sh # build arm-linux-musleabi (gcc 4.9.4 + musl 1.1.24) via pinned musl-cross-make
  headers.sh         # make headers_install per kernel ref for packages/ builds
  build-kernel.sh    # zImage + modules per board (defconfig + fragment + drv/ patches)
  prefix/<name>/     # toolchain checkouts (not committed)
  src/<kernel-id>/   # kernel checkouts (not committed)
  build/             # musl-cross-make checkout (not committed)
```

## `toolchains.yml` spec

```yaml
default: gcc-4.9-musl-armv5te
toolchains:
  - name: gcc-4.9-musl-armv5te   # ARM9 primary
    gcc: "4.9.4"          # old GCC: needed for 2.4/2.6 downstream kernels
    libc: musl-1.1.24
    target: arm-linux-musleabi
    march: armv5te
    cflags: "-Os -march=armv5te -mtune=arm926ej-s -msoft-float -marm"
  - name: gcc-4.9-musl-armv4t    # ARM7TDMI fallback
    gcc: "4.9.4"
    libc: musl-1.1.24
    target: arm-linux-musleabi
    march: armv4t
    cflags: "-Os -march=armv4t -msoft-float -marm -mthumb-interwork"
```

## `kernel-refs.yml` spec

```yaml
kernels:
  - id: versatile-2.6.32
    repo: https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
    branch: v2.6.32.27
    tag_or_sha: v2.6.32.27
    headers_pkg: linux-headers-2.6.32-versatile
  - id: trout-2.6.32-galoula   # prebuilt variant: no source tree
    kind: prebuilt
    image: bin/qcom/msm7201a/htc-dream/zImage
    image_sha256: <hex>
    modules: bin/qcom/msm7201a/htc-dream/Modules-2.6.32_GALOULA-001.tar.bz2
    modules_sha256: <hex>
    origin: <where the binaries came from>
    headers_pkg: none (prebuilt image; no headers to install)
```

Source entries (`repo`/`branch`/`tag_or_sha`, optional `base_defconfig`/
`fragment`) are cloned by `fetch.sh` and compiled by `build-kernel.sh`
(with `drv/` patches). Prebuilt entries (`kind: prebuilt`) skip all of
that: `build-kernel.sh` SHA-verifies the vendored files, stages
`out/<board>/zImage` + `out/<board>/modinst`, and records
`out/<board>/kernel.provenance`. Either way the SHA pin is mandatory —
never an unpinned URL or `latest`.

## CPU tiers

Low to high: `armv4t` (ARM7TDMI) < `armv5te` (ARM9) < `armv6`
(ARM11, highest/preferred). `armv6` userland runs on ARM11 boards
(`htc-dream`, `htc-hd2`) and is the tier to target for new ports.

ARM7/ARM9 caveat: certain software assumes ARMv6+ (media extensions,
unaligned access, stronger atomics) and can fail on `armv4t`/`armv5te`
builds (illegal instruction, missing-feature fallbacks, or disabled
packages). When a recipe only passes on ARM11, gate it `arch: [armv6]`
with a comment and keep the ARM7/9 failure noted in the recipe.

## Rules

1. Downstream kernels only, pinned by SHA — never `master`/`latest`. Expect 2.4/2.6-era trees for ARM7TDMI/ARM9; ARM11 boards use 2.6.29–2.6.32-era MSM trees.
2. GCC 4.9-era + musl/EABI for ARMv4T (ARM7TDMI) / ARMv5TE (ARM9) compat. Newer GCC breaks 2.4/2.6 builds and drops ARMv4T tuning. ARM11/armv6 userland uses period armel (gcc 4.4); trout kernels additionally need the AOSP arm-eabi-4.3.1 prebuilt. Document exceptions per-SoC.
3. Soft-float EABI only — none of the supported cores have VFP/NEON in this tree's configs. ARM instruction set (`-marm`); Thumb-1 interwork allowed on ARMv4T, Thumb-2 forbidden. Kernels must enable `CONFIG_AEABI` (+ `CONFIG_OABI_COMPAT` where the downstream tree needs it).
4. 32 MB RAM rule: always `-Os`, no `-O2/-O3`, `--gc-sections`, no debug info in shipped artifacts.
5. Kernel headers are generated once per `kernel-refs.yml` entry and consumed by `packages/` builds.
6. Host requirement: x86_64 Linux only. No native on-device compilation.
7. Repo arch follows bpm's mapping: `armv4t`/`armv5te` → `arm32l`, `armv6` → `arm32` (see `env.sh` `REPO_ARCH`).
8. Cross toolchains are built by `build-toolchain.sh` (musl-cross-make
   pinned by commit; GCC 4.9.4 hash vendored since upstream dropped it),
   not fetched — except the trout AOSP prebuilt (see `fetch.sh`).
9. musl-cross-make does not ship kernel UAPI headers in the prefix
   sysroot: populate once per toolchain with
   `make -C toolchain/build/musl-cross-make/linux-<ver> ARCH=arm
   INSTALL_HDR_PATH=toolchain/prefix/<name>/<target> headers_install`
   (or `headers.sh` against a kernel-ref tree).
EOF

cat > "$root/toolchain/env.sh" <<'EOF'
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
	armv6)   tc=gcc-4.4-arm-linux-gnueabi; repoch=arm32 ;;
	*) echo "env.sh: unknown arch $arch (want armv4t|armv5te|armv6)" >&2; exit 1 ;;
esac

# tc -> target triplet + cflags (kept in sync with toolchains.yml)
case "$tc" in
	gcc-4.9-musl-armv4t)     target=arm-linux-musleabi;  cflags="-Os -march=armv4t -msoft-float -marm -mthumb-interwork" ;;
	gcc-4.9-musl-armv5te)    target=arm-linux-musleabi;  cflags="-Os -march=armv5te -mtune=arm926ej-s -msoft-float -marm" ;;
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
	trout-*) kcross="$root/toolchain/prefix/gcc-4.3.1-arm-eabi/bin/arm-eabi-"
		[ -x "${kcross}gcc" ] || echo "env.sh: WARNING: trout kernel toolchain missing" >&2 ;;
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
EOF
chmod +x "$root/toolchain/env.sh"
echo "env.sh + SPEC ok"

cat > "$root/toolchain/fetch.sh" <<'EOF'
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
EOF
chmod +x "$root/toolchain/fetch.sh"

cat > "$root/toolchain/headers.sh" <<'EOF'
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
EOF
chmod +x "$root/toolchain/headers.sh"
echo "fetch.sh + headers.sh ok"

cat > "$root/toolchain/build-kernel.sh" <<'EOF'
#!/bin/sh
# toolchain/build-kernel.sh — build zImage + modules for a board. POSIX sh.
# Usage: build-kernel.sh --board <codename> [--jobs N] [--out out/<board>]
# Reads board/<b>/device.yml (kernel ref/defconfig/fragment), applies
# toolchain/configs fragment + drv/*/ patches scoped to the board.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"

board=""; jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"; out=""
while [ $# -gt 0 ]; do
	case "$1" in
		--board) board="$2"; shift 2 ;;
		--jobs) jobs="$2"; shift 2 ;;
		--out) out="$2"; shift 2 ;;
		*) echo "usage: build-kernel.sh --board <codename> [--jobs N]" >&2; exit 1 ;;
	esac
done
[ -n "$board" ] || { echo "usage: build-kernel.sh --board <codename>" >&2; exit 1; }

dev="$root/board/$board/device.yml"
[ -f "$dev" ] || { echo "build-kernel.sh: $dev not found" >&2; exit 1; }

kref="$(sed -n 's/^  ref: //p' "$dev" | head -n1)"
defc="$(sed -n 's/^  defconfig: //p' "$dev" | head -n1)"
frag="$(sed -n 's/^  fragment: //p' "$dev" | head -n1)"
[ -n "$kref" ] || { echo "build-kernel.sh: kernel ref missing in $dev" >&2; exit 1; }
[ -n "$out" ] || out="$root/out/$board"

# ref entry accessor (flat keys inside the kref paragraph of kernel-refs.yml)
refget() { # <key> -> value
	awk -v id="$kref" -v k="$1" '
		/^  - id: / { cur=$3 }
		cur == id && index($0, "    " k ": ") == 1 { print substr($0, length(k) + 7); exit }
	' "$root/toolchain/kernel-refs.yml"
}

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
			CONFIG_*=y|CONFIG_*=m) kset "$src/.config" "${line%%=*}" "${line#*=}" ;;
			CONFIG_*='"'*'"')      kset "$src/.config" "${line%%=*}" "${line#*=}" ;;
		esac
	done < "$root/$frag"
	grep -E '^# CONFIG_.* is not set' "$root/$frag" \
		| sed -E 's/^# (CONFIG_[A-Za-z0-9_]+) is not set/\1/' \
		| while read -r key; do [ -n "$key" ] && kset "$src/.config" "$key" n || true; done || true
fi

# drv patches scoped to this board (boards: ["*"] or [board, ...]).
# Idempotent: skip patches already applied (verified via reverse dry-run).
for d in "$root"/drv/*/*/DRV.yml; do
	[ -f "$d" ] || continue
	boards="$(sed -n 's/^boards: //p' "$d" | head -n1)"
	case "$boards" in
		*'"*"'*|*"$board"*) : ;;
		*) continue ;;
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
EOF
chmod +x "$root/toolchain/build-kernel.sh"
echo "build-kernel.sh ok"

cat > "$root/toolchain/build-toolchain.sh" <<'EOF'
#!/bin/sh
# toolchain/build-toolchain.sh — build the pinned musl cross via musl-cross-make. POSIX sh.
# Usage: build-toolchain.sh [--jobs N] [--mcm-dir <dir>]
# Builds arm-linux-musleabi (GCC 4.9.4 + musl 1.1.24 + binutils 2.25.1) once,
# installs to toolchain/prefix/gcc-4.9-musl-armv5te/, symlinks the armv4t
# variant at toolchain/prefix/gcc-4.9-musl-armv4t/ (same triplet, CFLAGS
# in toolchain/env.sh select the arch). Trout toolchains are NOT built
# here — see toolchain/fetch.sh (AOSP prebuilt) and toolchains.yml.
set -eu

here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"

jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
mcm_dir="$root/toolchain/build/musl-cross-make"
while [ $# -gt 0 ]; do
	case "$1" in
		--jobs) jobs="$2"; shift 2 ;;
		--mcm-dir) mcm_dir="$2"; shift 2 ;;
		*) echo "usage: build-toolchain.sh [--jobs N] [--mcm-dir DIR]" >&2; exit 1 ;;
	esac
done

MCM_REPO="https://github.com/richfelker/musl-cross-make"
MCM_PIN="227df8b99103f9c59f6570babf892978e293082f"
GCC_TARBALL_SHA1="5bb0b783a57a62b11f1f9bd2aa37145da221d3d0"

if [ -d "$mcm_dir/.git" ]; then
	echo "-- musl-cross-make exists at $mcm_dir"
	git -C "$mcm_dir" fetch -q origin || true
else
	echo "-- cloning musl-cross-make"
	mkdir -p "$(dirname "$mcm_dir")"
	git clone "$MCM_REPO" "$mcm_dir"
fi
git -C "$mcm_dir" checkout -q "$MCM_PIN"

# GCC 4.9.4 predates current musl-cross-make's hash set: add our pin.
# (musl 1.1.24 + binutils 2.25.1 hashes ship upstream.)
if [ ! -f "$mcm_dir/hashes/gcc-4.9.4.tar.bz2.sha1" ]; then
	echo "$GCC_TARBALL_SHA1  gcc-4.9.4.tar.bz2" > "$mcm_dir/hashes/gcc-4.9.4.tar.bz2.sha1"
fi

# Our musl/gcc-4.9 fixes, carried in toolchain/patches-mcm/ (upstream
# musl-cross-make dropped gcc-4.9 support):
#  0001: libstdc++ os_defines.h uses __GLIBC_PREREQ with no musl fallback.
#  0002: backport of upstream 5.3 0001-musl.diff, ARM + shared hunks only.
#  0003: libitm arm hwcap includes <sys/fcntl.h>; musl redirects with a
#        #warning that trips libitm's -Werror.
mkdir -p "$mcm_dir/patches/gcc-4.9.4"
cp "$root/toolchain/patches-mcm/gcc-4.9.4/"*.patch "$mcm_dir/patches/gcc-4.9.4/"
# Upstream-corrupt backport @ $MCM_PIN: patches/musl-1.1.24/
# cve-2026-40200-old.diff ([PATCH 2/3]) contains a stray '+======='
# line (leftover conflict marker) that lands in qsort.c and breaks
# the musl build. Strip it and repair that hunk's line count
# (17 -> 16 added lines). Idempotent.
badpatch="$mcm_dir/patches/musl-1.1.24/cve-2026-40200-old.diff"
if grep -q '^+=======$' "$badpatch"; then
	sed -i -e '/^\+=======$/d' -e 's/^@@ -88,10 +88,17 @@/@@ -88,10 +88,16 @@/' "$badpatch"
	echo "-- repaired stray conflict marker in musl qsort backport"
fi

out="$root/toolchain/prefix/gcc-4.9-musl-armv5te"
cat > "$mcm_dir/config.mak" <<EOF2
# GENERATED by toolchain/build-toolchain.sh — do not edit.
TARGET = arm-linux-musleabi
OUTPUT = $out
GCC_VER = 4.9.4
MUSL_VER = 1.1.24
BINUTILS_VER = 2.25.1
# Full kernel tarball (cdn.kernel.org) instead of the default headers
# tarball whose mirror 403s. Equivalent for musl's header sanitizing.
LINUX_VER = 4.19.90
# ftpmirror.gnu.org drops old releases and 403s: point all GNU sites
# (GCC/BINUTILS/GMP/MPC/MPFR derive from GNU_SITE, assigned before
# config.mak is included, so this override wins) at ftp.gnu.org.
GNU_SITE = https://ftp.gnu.org/gnu
# Leave gcc's default ARM arch (armv4t): toolchain/env.sh always passes
# explicit -march= per board, and the default stays the safe subset.
EOF2

echo "== building arm-linux-musleabi (gcc 4.9.4 + musl 1.1.24) -> $out =="
triple="arm-linux-musleabi"
# Host-compat flags: modern host GCC (10+) building GCC 4.9 needs
# -std=gnu++11 (bool++ removed in C++17) for C++ and -fcommon
# (multiple-definition default changed) for C. Exported so every
# make invocation below inherits them.
export CFLAGS="-g -O2 -fcommon"
export CXXFLAGS="-g -O2 -std=gnu++11 -fcommon"
export BOOT_CFLAGS="-g -O2 -fcommon"
make -C "$mcm_dir" extract_all
make -C "$mcm_dir" "build/local/$triple/config.mak"
# Upstream only links BUILD_DIR/Makefile as part of all/install; src_gcc
# below needs it now (else: \"No rule to make target 'src_gcc'\").
ln -sf ../../../litecross/Makefile "$mcm_dir/build/local/$triple/Makefile"
make -C "$mcm_dir/build/local/$triple" src_gcc
# Materialize libgcc (COW-farm `..` escape: per-target src_gcc/libgcc is
# a symlink; gcc's own -I paths contain libgcc/../gcc, which resolves
# through the link into the pristine .orig tree, silently un-patching
# the build). Idempotent for re-runs.
if [ -h "$mcm_dir/build/local/$triple/src_gcc/libgcc" ]; then
	rm "$mcm_dir/build/local/$triple/src_gcc/libgcc"
	cp -rL "$mcm_dir/gcc-4.9.4/libgcc" "$mcm_dir/build/local/$triple/src_gcc/libgcc"
fi
# NOTE: `all` builds but does not install; `install` assembles $out.
make -C "$mcm_dir" -j"$jobs"
make -C "$mcm_dir" install
"$out/bin/arm-linux-musleabi-gcc" --version | head -n1

# armv4t variant: identical triplet, arch selected by CFLAGS.
ln -sfn gcc-4.9-musl-armv5te "$root/toolchain/prefix/gcc-4.9-musl-armv4t"
echo "ok: $out (+ armv4t symlink)"
EOF
chmod +x "$root/toolchain/build-toolchain.sh"
echo "build-toolchain.sh ok"
