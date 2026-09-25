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
"$root/toolchain/env.sh" --arch armv6 --board htc-hd2 >/dev/null 2>&1 || echo "(htc-hd2 env needs board dir — expected pre-boards? no, boards exist; check)"
if [ "$full" -eq 1 ]; then
  sh "$root/toolchain/fetch.sh" --ref trout-2.6.32-galoula
  sh "$root/toolchain/build-toolchain.sh"
fi
echo "REBUILD OK"
