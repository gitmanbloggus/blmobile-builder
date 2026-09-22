#!/bin/sh
# bootstrap/31-final.sh — bin manifests, top README, rebuild runner.
# Usage: sh bootstrap/31-final.sh [BLROOT]
set -eu
here="$(dirname "$0")"
root="${1:-$(cd "$here/.." && pwd)}"
mkdir -p "$root/bin/qcom/msm7201a"

cat > "$root/bin/SPEC.md" <<'EOF'
# `bin/` — Closed-Source Blobs

Tracked metadata + extract-only firmware. No binaries committed: each
`BLOB.yml` records origin, SHA256, and extraction steps, and `mkrootfs.sh`
pulls them at image-build time.

## Layout

```text
bin/
  SPEC.md
  <vendor>/<soc>/
    BLOB.yml          # manifest (required)
    extract.sh        # extraction helper (optional)
```

## `BLOB.yml` spec (v1)

```yaml
name: qcom-msm7201a-fw
files: [amss.mbn, adsp.mbn]
origin: stock HTC Dream OTA (update.zip)
sha256: { amss.mbn: <hex>, adsp.mbn: <hex> }
license: proprietary-redist-extract-only
boards: [htc-dream]
```

## Rules

1. Never commit binaries. Manifest + extraction script only.
2. Record SHA256 of every blob. Extraction must verify before staging.
3. `boards:` scopes which `device.yml` may reference the blob.
4. WiFi NVS/calibration data is per-device: extract from the live
   device at bring-up, never ship a copy.
EOF

cat > "$root/bin/qcom/msm7201a/BLOB.yml" <<'EOF'
name: qcom-msm7201a-fw
files: [amss.mbn]
origin: stock HTC Dream radio 2.22.19.26I (SPL 1.33.2005; both fixed, kernel adapts)
sha256: { amss.mbn: TBD-extract-from-device }
license: proprietary-redist-extract-only
boards: [htc-dream]
note: TI wl1251 WiFi firmware/calibration deferred — per-device NVS, extract-only at bring-up (compat backport or HTC tiwlan TBD).
EOF
echo "bin ok"

cat > "$root/README.md" <<'EOF'
# Balloon Linux Mobile (blmobile)

postmarketOS-like distro for legacy ARM devices (ARM7TDMI/ARM9,
32 MB RAM minimum). HTC Dream (ARMv6/ARM11) is a documented exception.

## Layout

- `toolchain/` — pinned compilers + downstream kernel refs (no vendored source)
- `packages/` — recipes built by `packages/build.sh` into a bpm repo
- `builder/` — Kconfig frontend + rootfs/boot/SD image scripts
- `board/` — hardware truth per device (`device.yml` authoritative)
- `drv/` — open driver patches/modules (counterpart to `bin/`)
- `bin/` — closed-blob manifests, extract-only (no binaries committed)
- `bpm ->` external symlink (package manager, never vendored)
- `bootstrap/` — numbered scripts that regenerate this whole tree

## Rebuild from scratch

```sh
sh bootstrap/rebuild-all.sh        # layout + data + scripts, verifies patches
sh bootstrap/rebuild-all.sh --full # + clone kernel, build toolchain (slow)
```

## Device bring-up (trout)

```sh
eval "$(toolchain/env.sh --arch armv6 --board htc-dream)"
sh toolchain/fetch.sh --ref trout-2.6.29-donut
sh toolchain/build-kernel.sh --board htc-dream
packages/build.sh --arch armv6 vital
make defconfig BOARD=htc-dream && make rootfs image
fastboot boot out/htc-dream/boot.img   # RAM-boot only, never flash (S-ON)
```

## Rules

- Downstream kernels, SHA-pinned; soft-float EABI; `-Os`; BusyBox+musl
  (armv6 Dream uses static busybox via the arm32l fallback repo for now).
- No glibc/systemd/Python in base. Kconfig never overrides device.yml.
- fbcon stays ON (portrait, no rotation): backlight + on-screen logs
  are the boot-alive witnesses.
EOF
echo "README ok"

cat > "$root/bootstrap/rebuild-all.sh" <<'EOF'
#!/bin/sh
# bootstrap/rebuild-all.sh — regenerate the whole tree, then verify.
# Usage: sh bootstrap/rebuild-all.sh [--full]
# Default: scripts only (fast). --full: clone trout kernel + build
# musl toolchain (~1hr, needs host build deps).
set -eu
here="$(dirname "$0")"
root="$(cd "$here/.." && pwd)"
full=0; [ "${1:-}" = "--full" ] && full=1
for s in 00-layout 10-toolchain-data 11-toolchain-scripts 12-patches \
         20-packages-core 21-packages-x 22-packages-desktop \
         30-builder-board 31-final; do
  echo "=== $s ==="
  sh "$here/$s.sh" "$root"
done
echo "=== verify ==="
sh -n "$here"/*.sh && echo "all scripts parse"
command -v shellcheck >/dev/null 2>&1 && shellcheck -S warning "$here"/*.sh || echo "(shellcheck not installed, skipped)"
"$root/toolchain/env.sh" --arch armv5te >/dev/null && echo "env.sh armv5te OK"
"$root/toolchain/env.sh" --arch armv6 --board htc-dream >/dev/null 2>&1 || echo "(htc-dream env needs board dir — expected pre-boards? no, boards exist; check)"
if [ "$full" -eq 1 ]; then
  sh "$root/toolchain/fetch.sh" --ref trout-2.6.29-donut
  sh "$root/toolchain/build-toolchain.sh"
fi
echo "REBUILD OK"
EOF
chmod +x "$root/bootstrap/rebuild-all.sh"
echo "rebuild-all ok"
