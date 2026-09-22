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
