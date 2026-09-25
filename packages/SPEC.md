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
