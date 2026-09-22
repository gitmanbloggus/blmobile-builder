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
  - id: s3c24xx-2.6.32
    repo: https://github.com/.../s3c24xx-2.6.32.git
    tag_or_sha: abc1234
    headers_pkg: linux-headers-2.6.32-s3c24xx
```

## Rules

1. Downstream kernels only, pinned by SHA — never `master`/`latest`. Expect 2.4/2.6-era trees for ARM7TDMI/ARM9.
2. GCC 4.9-era + musl/EABI for ARMv4T (ARM7TDMI) / ARMv5TE (ARM9) compat. Newer GCC breaks 2.4/2.6 builds and drops ARMv4T tuning. Document exceptions per-SoC.
3. Soft-float EABI (`musleabi`) only — ARM7TDMI/ARM9 have no VFP/NEON. ARM instruction set (`-marm`); Thumb-1 interwork allowed on ARMv4T, Thumb-2 forbidden. Kernels must enable `CONFIG_AEABI` (+ `CONFIG_OABI_COMPAT` where the downstream tree needs it).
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
