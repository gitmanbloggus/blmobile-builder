# `drv/` — Open-Source Drivers

In-tree backports, out-of-tree modules, and patch series for downstream kernels. Open counterpart to `bin/`.

## Layout

```text
drv/
  SPEC.md
  <subsystem>/<driver>/
    DRV.yml           # manifest (required)
    patches/NN-*.patch
    Kbuild.inc        # extra obj-m lines (optional)
    src/              # out-of-tree source, if any
```

Example: `drv/input/s3c2410-ts/`, `drv/gpu/fb-legacy/`

## `DRV.yml` spec (v1)

```yaml
name: s3c2410-ts
type: patch-series | out-of-tree   # no in-tree forks
kernels: [2.6.26, 2.6.32]           # downstream versions it applies to
boards: ["*"]                      # or [codename, ...]
config: CONFIG_TOUCHSCREEN_S3C2410=y
build: { obj-m: [s3c2410_ts.ko] }
ram_cost_kb: 32
```

## Rules

1. Upstream-first: patches must reference origin commit/ML link in header.
2. Numbered patches (`NN-*.patch`) apply with `patch -p1` in order. Must apply cleanly to the `toolchain/kernel-refs` tag.
3. No binary blobs — those go in `bin/`. No firmware here except BSD/MIT-licensed headers.
4. Each driver documents RAM cost. Reject drivers costing > 1 MB resident on 32 MB targets unless board-scoped.
5. Must build with `-Os -march=armv4t|armv5te -marm -msoft-float`; no Thumb-2, no VFP/NEON, no floating point in kernel space. ARMv4T builds must use `-mthumb-interwork` if any Thumb-1 code is linked.
6. `board/<codename>/device.yml` selects drivers via `config:` fragments; `builder/` compiles them as modules where possible to keep base zImage < 3 MB.
