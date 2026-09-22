#!/bin/sh
# Locate (and if needed, build) the kernel Kconfig frontend.
# Reuses the downstream kernel tree — never vendors kconfig.
# Usage: kconfig-find.sh conf|mconf
# Env: KERNEL_SRC (preferred) or KERNEL_REF + toolchain/kernel-refs.yml lookup.
set -eu

prog="${1:?usage: kconfig-find.sh conf|mconf}"

# 1. Explicit kernel tree wins.
if [ -n "${KERNEL_SRC:-}" ] && [ -x "$KERNEL_SRC/scripts/kconfig/$prog" ]; then
	exec "$KERNEL_SRC/scripts/kconfig/$prog"
fi

# 2. Try to resolve KERNEL_REF via toolchain/kernel-refs.yml (id -> checkout dir).
# Expected checkout: toolchain/src/<id>/ (see toolchain/SPEC.md).
here="$(dirname "$0")"
root="$here/../.."
ref="${KERNEL_REF:-}"
if [ -n "$ref" ] && [ -x "$root/toolchain/src/$ref/scripts/kconfig/$prog" ]; then
	exec "$root/toolchain/src/$ref/scripts/kconfig/$prog"
fi

# 3. Build it from the kernel tree if sources are present but binary is not.
for ks in "${KERNEL_SRC:-}" "$root/toolchain/src/${ref:-__none__}"; do
	if [ -n "$ks" ] && [ -f "$ks/scripts/kconfig/Makefile" ]; then
		if make -C "$ks" "scripts/kconfig/$prog" >/dev/null 2>&1; then
			exec "$ks/scripts/kconfig/$prog"
		fi
	fi
done

# 4. Fallback: system kconfig tools (e.g. from kconfig package) or kconfiglib.
if command -v "$prog" >/dev/null 2>&1; then
	exec "$prog"
fi
if [ "$prog" = "menuconfig" ] && command -v menuconfig.py >/dev/null 2>&1; then
	exec menuconfig.py
fi

cat >&2 <<EOF2
kconfig-find.sh: cannot find '$prog'.
Set KERNEL_SRC=/path/to/downstream-kernel (with scripts/kconfig/),
or install a system '$prog' binary.
EOF2
exit 1
